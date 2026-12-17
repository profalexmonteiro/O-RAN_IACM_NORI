#!/bin/bash
# Prepares a new OpenRAN@Brasil Blueprint VM to run the Intent-Aware CMF
# experiment (ric-plt-conflictmgr-iacm) with run_experiment.sh:
#
#   1. checks the environment (tools, Near-RT RIC in ricplt, local registry,
#      ric-plt-conflictmgr-iacm submodule, LF line endings) and installs
#      libssl-dev with apt if missing (asks for the sudo password);
#   2. installs nori-cmf in the ns-3 NORI module: clones contrib/nori if missing
#      and applies nori-cmf/nori-cmf-examples-model.patch (skipped when already
#      applied), copies the documentation and run_nori_cmf.sh;
#   3. builds nori-cmf and runs a 30 s offline test (no RIC);
#   4. builds and pushes the images conflictmgr, sdl-observer, xappmro,
#      xappmlb, xappml, xappfocused and xappattacker to the local registry and
#      onboards the xApp charts with dms_cli;
#   5. installs the Conflict Manager in ricplt (Helm release r4-conflictmgr)
#      and checks its REST API.
# With --secure, also what run_experiment.sh needs for the campaigns with the CM
# security (--cm-values, --cm-pki, --cm-transport, --e2term-guard):
#   - patches/e2sim, so that the E2 nodes acknowledge the RIC Control (sudo);
#     it also changes the e2sim used by O-RAN_CMF_NORI;
#   - certificates of the CM and of its clients, and their Secrets (gen-pki.sh);
#   - deploy/pki/out/values-security.yaml (tools/gen-security-values.py).
# The xApps are installed by run_experiment.sh, fresh for every scenario.
# Running it again is safe: every step checks what is already done.
#
# Usage:
#   ./install.sh                        # everything
#   ./install.sh --skip-images          # reuse the images already in the registry
#
# Options:
#   --ns3-dir <dir>       ns-3 checkout (default ~/ns-3-dev)
#   --nori-repo <url>     NORI repository cloned when contrib/nori is missing
#                         (default https://github.com/lasseufpa/nori.git)
#   --skip-test           do not run the offline ns-3 test
#   --skip-images         do not build/push the images
#   --skip-cm             do not install the Conflict Manager
#   --secure              prepare the campaigns with the CM security (see above)
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
NS3_DIR="$HOME/ns-3-dev"
NORI_REPO="https://github.com/lasseufpa/nori.git"
REGISTRY=127.0.0.1:5001
# Imagens do IACM: <nome>-iacm:1.0.0. O O-RAN_CMF_NORI publica conflictmgr e
# xapp* no mesmo registro: nomes próprios evitam que um projeto troque a imagem
# do outro. Devem coincidir com image.name em xapp-*/init/config-file.json.
TEST=1
IMAGES=1
CM=1
SECURE=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --ns3-dir) NS3_DIR="$2"; shift 2 ;;
        --nori-repo) NORI_REPO="$2"; shift 2 ;;
        --skip-test) TEST=0; shift ;;
        --skip-images) IMAGES=0; shift ;;
        --skip-cm) CM=0; shift ;;
        --secure) SECURE=1; shift ;;
        -h|--help) sed -n '2,/^set /{/^#/p}' "$0"; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
done

STEP=0
step() { STEP=$((STEP + 1)); echo; echo "[$(date +%H:%M:%S)] ===== $STEP. $* ====="; }
ok() { echo "  ok: $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }
# Pede a senha do sudo no terminal; sem terminal, falha em vez de travar.
need_sudo() { # comando sugerido na mensagem de erro
    [[ $EUID -eq 0 ]] || sudo -n true 2>/dev/null || { [[ -t 0 ]] && sudo -v; } ||
        die "sudo needs a password, run in a terminal: $1"
}
# O mesmo lock do run_experiment.sh: este script recompila o ns-3 e reinstala o
# CM, o que estragaria uma campanha em andamento.
exec 8>/tmp/nori-run-experiment.lock
flock -n 8 || die "run_experiment.sh (of this or of the other O-RAN_*_NORI project) is running: wait for it to finish"
LOGDIR=$(mktemp -d -t cmf-install-XXXXXX)
echo "Logs: $LOGDIR"

# ---------------------------------------------------------------------------
step "Environment"
for c in git kubectl helm dms_cli docker curl python3 openssl; do
    command -v $c >/dev/null || die "$c not found in PATH"
done
ok "git kubectl helm dms_cli docker curl python3 openssl"
# O nori-cmf só fala HTTPS/mTLS com o CM (run_experiment.sh --cm-pki) se for
# compilado com a OpenSSL: instala a libssl-dev antes do build do ns-3.
has_libssl_dev() { dpkg-query -W -f='${Status}' libssl-dev 2>/dev/null | grep -q "install ok installed"; }
if ! has_libssl_dev; then
    command -v apt-get >/dev/null || die "libssl-dev not installed and apt-get not found: install the OpenSSL headers"
    [[ $EUID -eq 0 ]] && SUDO="" || SUDO="sudo"
    if [[ -n $SUDO ]]; then
        echo "  installing libssl-dev (sudo)"
        need_sudo "sudo apt-get install -y libssl-dev"
    fi
    # Índice do apt velho ou vazio: atualiza e tenta de novo.
    $SUDO apt-get install -y libssl-dev > "$LOGDIR/apt-libssl-dev.log" 2>&1 ||
        { $SUDO apt-get update && $SUDO apt-get install -y libssl-dev; } >> "$LOGDIR/apt-libssl-dev.log" 2>&1 ||
        { tail -20 "$LOGDIR/apt-libssl-dev.log"; die "apt-get install libssl-dev failed"; }
    has_libssl_dev || die "libssl-dev still missing after apt-get, see $LOGDIR/apt-libssl-dev.log"
fi
ok "libssl-dev"
if [[ ! -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]]; then
    git -C "$ROOT" submodule update --init ric-plt-conflictmgr-iacm > "$LOGDIR/submodule.log" 2>&1 || true
    [[ -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]] ||
        die "ric-plt-conflictmgr-iacm is empty: run git submodule update --init, or copy the directory (see $LOGDIR/submodule.log)"
fi
ok "ric-plt-conflictmgr-iacm present"
# Um git pull não atualiza o submódulo: o CM ficaria numa versão antiga. Só
# avisa, porque a diferença pode ser trabalho local.
want=$(git -C "$ROOT" ls-tree HEAD ric-plt-conflictmgr-iacm 2>/dev/null | awk '{print $3}')
have=$(git -C "$ROOT/ric-plt-conflictmgr-iacm" rev-parse HEAD 2>/dev/null || true)
if [[ -n $want && -n $have && $want != "$have" ]]; then
    echo "  WARNING: ric-plt-conflictmgr-iacm is at ${have:0:7}, this repository expects ${want:0:7}: git submodule update ric-plt-conflictmgr-iacm"
fi
if [[ $SECURE -eq 1 ]]; then
    for f in deploy/pki/gen-pki.sh deploy/pki/values-enforce.yaml deploy/e2term-guard/Dockerfile; do
        [[ -f "$ROOT/ric-plt-conflictmgr-iacm/$f" ]] ||
            die "--secure: ric-plt-conflictmgr-iacm/$f not found (old submodule commit? git submodule update ric-plt-conflictmgr-iacm)"
    done
    [[ -d "${E2SIM_SRC:-$HOME/e2sim}/e2sim" ]] || die "--secure: e2sim source not found in ${E2SIM_SRC:-$HOME/e2sim} (E2SIM_SRC=<dir>)"
fi
# Files copied from Windows keep CRLF: bash scripts fail with $'\r' and the NORI
# patch does not apply to the LF sources of NORI.
crlf_files() { # dir: text files that run on Linux and contain CR
    # patches/e2sim fica de fora: o patch tem CR porque a fonte do e2sim tem.
    find "$1" \( -name .git -o -path '*/patches/e2sim' \) -prune -o -type f \( -name '*.sh' -o -name '*.patch' -o -name '*.cc' -o -name '*.py' \
        -o -name Dockerfile \) -print | while IFS= read -r f; do
        [[ $(tr -dc '\r' < "$f" | head -c 1 | wc -c) -eq 0 ]] || echo "$f"
    done
}
crlf=$(crlf_files "$ROOT")
[[ -z "$crlf" ]] || die "files with CRLF line endings (copied from Windows?):
$crlf
convert them with:  sed -i 's/\r\$//' <files>"
ok "LF line endings"
# Copies from Windows or zip archives lose the executable bit: the deploy scripts
# are run directly by this script and by run_experiment.sh.
find "$ROOT" -name .git -prune -o -type f -name '*.sh' ! -perm -u+x -print0 | xargs -0 -r chmod +x
ok "shell scripts executable"
kubectl get ns ricplt >/dev/null 2>&1 || die "namespace ricplt not found: deploy the Near-RT RIC first"
notready=$(kubectl get pods -n ricplt --no-headers | awk '{split($2,a,"/"); if (a[1]!=a[2] || $3!="Running") print $1" "$2" "$3}')
[[ -z "$notready" ]] || die "pods not ready in ricplt:
$notready"
kubectl get pods -n ricplt --no-headers | grep e2term-alpha >/dev/null || die "e2term not found in ricplt"
kubectl get configmap -n ricplt configmap-ricplt-dbaas-appconfig >/dev/null 2>&1 ||
    die "configmap-ricplt-dbaas-appconfig not found in ricplt (the CM reads the SDL settings from it)"
ok "Near-RT RIC in ricplt"
kubectl get ns ricxapp >/dev/null 2>&1 || die "namespace ricxapp not found"
curl -sf -m 5 "http://$REGISTRY/v2/_catalog" >/dev/null || die "Docker registry $REGISTRY not reachable"
ok "registry $REGISTRY"
[[ -x "$NS3_DIR/ns3" ]] || die "ns-3 not found in $NS3_DIR (--ns3-dir)"
ok "ns-3 in $NS3_DIR"

# ---------------------------------------------------------------------------
step "nori-cmf in $NS3_DIR/contrib/nori"
NORI="$NS3_DIR/contrib/nori"
PATCH="$ROOT/nori-cmf/nori-cmf-examples-model.patch"
if [[ ! -d "$NORI" ]]; then
    git clone "$NORI_REPO" "$NORI" || die "git clone $NORI_REPO failed (--nori-repo)"
    ok "cloned $NORI_REPO"
fi
[[ -d "$NORI/.git" ]] || die "$NORI is not a git checkout: the patch needs one"
# examples/nori-cmf.cc is left out of the patch check and apply: the copy below
# installs the version of this repository, newer than the one in the patch.
# examples/nori-cmf-5gLena.cc is not in the patch: it is copied below too.
NOEX=--exclude=examples/nori-cmf.cc
if (cd "$NORI" && git apply --reverse --check $NOEX "$PATCH" 2>/dev/null); then
    ok "patch already applied"
elif (cd "$NORI" && git apply --check $NOEX "$PATCH" 2>"$LOGDIR/patch.log"); then
    (cd "$NORI" && git apply $NOEX "$PATCH")
    ok "patch applied"
else
    cat "$LOGDIR/patch.log" >&2
    die "the patch does not apply to $NORI: it expects the NORI commit 63c6c89 without local changes
(cd $NORI && git status && git log -1)"
fi
# A newer nori-cmf.cc in this repository (e.g. after git pull) wins over the patched copy.
for ex in nori-cmf.cc nori-cmf-5gLena.cc; do
    if ! cmp -s "$ROOT/nori-cmf/examples/$ex" "$NORI/examples/$ex"; then
        cp "$ROOT/nori-cmf/examples/$ex" "$NORI/examples/$ex"
        ok "examples/$ex updated from $ROOT/nori-cmf/examples"
    fi
done
# nori-cmf-5gLena (full 5G-LENA stack with handover) needs the scheduler fix in
# contrib/nr (patches/nr/README.md). It only replaces an abort by a discard.
NR_PATCH="$ROOT/patches/nr/0001-scheduler-ignore-released-rnti.patch"
NR="$NS3_DIR/contrib/nr"
if [[ -d "$NR/.git" ]]; then
    if (cd "$NR" && git apply --reverse --check "$NR_PATCH" 2>/dev/null); then
        ok "5G-LENA scheduler patch already applied"
    elif (cd "$NR" && git apply --check "$NR_PATCH" 2>/dev/null); then
        (cd "$NR" && git apply "$NR_PATCH")
        ok "5G-LENA scheduler patch applied ($NR)"
    else
        echo "  WARNING: patches/nr does not apply to $NR: nori-cmf-5gLena may abort at handovers (see patches/nr/README.md)"
    fi
fi
mkdir -p "$NORI/docs"
cp "$ROOT/nori-cmf/docs/nori-cmf.md" "$NORI/docs/"
cp "$ROOT/nori-cmf/run_nori_cmf.sh" "$NS3_DIR/"
ok "docs/nori-cmf.md and $NS3_DIR/run_nori_cmf.sh"

# ---------------------------------------------------------------------------
step "Building nori-cmf (the first build compiles the whole nori module: several minutes)"
cd "$NS3_DIR"
if ! ./ns3 show config >/dev/null 2>&1; then
    ./ns3 configure --enable-examples > "$LOGDIR/ns3-configure.log" 2>&1 ||
        { tail -20 "$LOGDIR/ns3-configure.log"; die "ns3 configure failed"; }
    ok "configured with --enable-examples"
elif ! ./ns3 show config 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g' | grep "^Examples *: *ON" >/dev/null; then
    die "ns-3 is configured with the examples off: ./ns3 configure --enable-examples (keep your other options)"
fi
./ns3 build nori-cmf > "$LOGDIR/ns3-build.log" 2>&1 ||
    { grep -i "error" "$LOGDIR/ns3-build.log" | head -20; die "build failed, see $LOGDIR/ns3-build.log"; }
ok "nori-cmf built"
# Binário de antes da libssl-dev: nem o CMake nem o make percebem a biblioteca
# nova sozinhos, por isso reconfigura e força a recompilação dos exemplos.
no_https() {
    local bin
    bin=$(ls build/contrib/nori/examples/ns3.*-nori-cmf-* 2>/dev/null | grep -v 5gLena | head -1)
    [[ -n $bin && $(strings "$bin" | grep -c "https needs OpenSSL") -gt 0 ]]
}
if no_https; then
    echo "  nori-cmf built without OpenSSL: reconfiguring and rebuilding"
    ./ns3 configure --enable-examples > "$LOGDIR/ns3-configure-openssl.log" 2>&1 ||
        { tail -20 "$LOGDIR/ns3-configure-openssl.log"; die "ns3 configure failed"; }
    touch contrib/nori/examples/nori-cmf.cc contrib/nori/examples/nori-cmf-5gLena.cc
    ./ns3 build nori-cmf > "$LOGDIR/ns3-build-openssl.log" 2>&1 ||
        { grep -i "error" "$LOGDIR/ns3-build-openssl.log" | head -20; die "build failed, see $LOGDIR/ns3-build-openssl.log"; }
    ! no_https || die "nori-cmf still without HTTPS after the rebuild, see $LOGDIR/ns3-build-openssl.log"
fi
ok "nori-cmf with HTTPS to the CM (OpenSSL)"

if [[ $SECURE -eq 1 ]]; then
    step "e2sim: acknowledge of the RIC Control (patches/e2sim)"
    # O ns-3 liga o e2sim de forma estática: o texto só existe na versão com patch.
    if [[ $(strings build/lib/libns3*-nori-*.so | grep -cF "Sent %s (requestor %ld, instance %ld, function %ld)") -gt 0 ]]; then
        ok "ns-3 already linked with the patched e2sim"
    else
        need_sudo "$ROOT/patches/e2sim/install.sh"
        NS3_DIR="$NS3_DIR" "$ROOT/patches/e2sim/install.sh" > "$LOGDIR/e2sim.log" 2>&1 ||
            { tail -20 "$LOGDIR/e2sim.log"; die "patches/e2sim/install.sh failed, see $LOGDIR/e2sim.log"; }
        ok "patched e2sim installed and ns-3 relinked (undo: patches/e2sim/install.sh --revert)"
    fi
fi

if [[ $TEST -eq 1 ]]; then
    step "Offline test (30 s, no RIC)"
    ./ns3 run "nori-cmf --useE2=0 --simTime=30 --outputDir=$LOGDIR/ns3-offline" > "$LOGDIR/ns3-offline.log" 2>&1 ||
        { tail -20 "$LOGDIR/ns3-offline.log"; die "offline run failed"; }
    grep -q "NORI CMF summary" "$LOGDIR/ns3-offline.log" || die "no summary in $LOGDIR/ns3-offline.log"
    ok "NORI CMF summary printed"
fi
cd "$ROOT"

# ---------------------------------------------------------------------------
if [[ $IMAGES -eq 1 ]]; then
    step "Images (the Conflict Manager build runs its Go tests)"
    (cd "$ROOT/ric-plt-conflictmgr-iacm" && docker build . -t $REGISTRY/conflictmgr-iacm:1.0.0 --network host) \
        > "$LOGDIR/docker-conflictmgr.log" 2>&1 ||
        { tail -30 "$LOGDIR/docker-conflictmgr.log"; die "conflictmgr image build failed"; }
    docker push -q $REGISTRY/conflictmgr-iacm:1.0.0 >/dev/null || die "push conflictmgr"
    ok "$REGISTRY/conflictmgr-iacm:1.0.0"
    (cd "$ROOT/sdl-observer" && docker build . -t $REGISTRY/sdl-observer:1.0.0 --network host) \
        > "$LOGDIR/docker-sdl-observer.log" 2>&1 ||
        { tail -30 "$LOGDIR/docker-sdl-observer.log"; die "sdl-observer image build failed"; }
    docker push -q $REGISTRY/sdl-observer:1.0.0 >/dev/null || die "push sdl-observer"
    ok "$REGISTRY/sdl-observer:1.0.0"
    for x in MRO MLB ML Focused Attacker; do
        n=xapp$(echo $x | tr A-Z a-z)
        (cd "$ROOT/xapp-$x" && docker build . -t $REGISTRY/$n-iacm:1.0.0 --network host) > "$LOGDIR/docker-$n.log" 2>&1 ||
            { tail -30 "$LOGDIR/docker-$n.log"; die "$n image build failed"; }
        docker push -q $REGISTRY/$n-iacm:1.0.0 >/dev/null || die "push $n"
        ok "$REGISTRY/$n-iacm:1.0.0"
    done
    # run_experiment.sh --e2term-guard --skip-build usa esta imagem.
    if [[ -f "$ROOT/ric-plt-conflictmgr-iacm/deploy/e2term-guard/Dockerfile" ]]; then
        (cd "$ROOT/ric-plt-conflictmgr-iacm/deploy/e2term-guard" && docker build . -t $REGISTRY/iacm-e2term-guard:1.0.0 --network host) \
            > "$LOGDIR/docker-e2term-guard.log" 2>&1 ||
            { tail -30 "$LOGDIR/docker-e2term-guard.log"; die "iacm-e2term-guard image build failed"; }
        docker push -q $REGISTRY/iacm-e2term-guard:1.0.0 >/dev/null || die "push iacm-e2term-guard"
        ok "$REGISTRY/iacm-e2term-guard:1.0.0"
    fi
fi

step "xApp charts (dms_cli onboard)"
for x in MRO MLB ML Focused Attacker; do
    (cd "$ROOT/xapp-$x" && dms_cli onboard init/config-file.json init/schema.json) > "$LOGDIR/onboard-$x.log" 2>&1 ||
        { cat "$LOGDIR/onboard-$x.log"; die "dms_cli onboard xapp$x failed"; }
    ok "xapp$(echo $x | tr A-Z a-z)"
done

# ---------------------------------------------------------------------------
if [[ $SECURE -eq 1 ]]; then
    step "Certificates and security values of the Conflict Manager"
    "$ROOT/ric-plt-conflictmgr-iacm/deploy/pki/gen-pki.sh" --apply > "$LOGDIR/gen-pki.log" 2>&1 ||
        { tail -20 "$LOGDIR/gen-pki.log"; die "gen-pki.sh failed"; }
    ok "certificates in ric-plt-conflictmgr-iacm/deploy/pki/out (private keys: keep them out of git), Secrets in ricplt and ricxapp"
    "$ROOT/tools/gen-security-values.py" > "$LOGDIR/security-values.log" 2>&1 ||
        { cat "$LOGDIR/security-values.log"; die "gen-security-values.py failed"; }
    ok "$(tail -1 "$LOGDIR/security-values.log")"
fi

# ---------------------------------------------------------------------------
if [[ $CM -eq 1 ]]; then
    step "SDL Observer + Conflict Manager in ricplt"
    "$ROOT/sdl-observer/deploy/deploy.sh" --skip-build > "$LOGDIR/deploy-sdl-observer.log" 2>&1 ||
        { tail -20 "$LOGDIR/deploy-sdl-observer.log"; die "SDL Observer installation failed"; }
    ok "sdl-observer running in ricplt"
    "$ROOT/ric-plt-conflictmgr-iacm/deploy/deploy.sh" --skip-build --evidence-secret iacm-evidence-tls > "$LOGDIR/deploy-cm.log" 2>&1 ||
        { tail -20 "$LOGDIR/deploy-cm.log"; die "Conflict Manager installation failed"; }
    ip=$(kubectl get svc -n ricplt service-ricplt-conflictmgr-http -o jsonpath='{.spec.clusterIP}')
    # The pod is ready a few seconds before kube-proxy routes the ClusterIP to it.
    for _ in $(seq 1 30); do curl -sf -m 5 "http://$ip:8080/ric/v1/cmf/results" >/dev/null && break; sleep 2; done
    curl -sf -m 10 "http://$ip:8080/ric/v1/cmf/results" >/dev/null || die "Conflict Manager REST API not reachable at $ip:8080"
    ok "r4-conflictmgr running, http://$ip:8080 (in the cluster: service-ricplt-conflictmgr-http.ricplt:8080)"
fi

echo
echo "Installation complete. Next:"
echo "  cd $ROOT"
echo "  ./run_experiment.sh --skip-build --scenarios \"iacm_nominal iacm_flood\" --sim-time 300 --warmup-time 50   # short test, ~15 min"
echo "  ./run_experiment.sh --skip-build --scenarios matrix --seeds 1-6                                      # 11 scenarios x 6 seeds x 1000 s, ~22-28 h"
if [[ $SECURE -eq 1 ]]; then
    cat <<'EOT'
With the CM security in enforce mode (add --results-dir <new dir>: campaigns with and without security do not mix):
  P=$PWD/ric-plt-conflictmgr-iacm/deploy/pki
  ./run_experiment.sh --skip-build --scenarios matrix --seeds 1-6 --results-dir results-enforce \
    --cm-values $P/out/values-security.yaml --cm-values $P/values-enforce.yaml --cm-pki $P/out \
    --cm-transport "xappmro=e2control xappmlb=e2control xappml=e2control xappfocused=e2control" --e2term-guard
EOT
fi
