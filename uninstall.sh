#!/bin/bash
# Removes from the Near-RT RIC of this VM what install.sh and run_experiment.sh
# of O-RAN_IACM_NORI installed, leaving a clean RIC for another experiment
# (e.g. O-RAN_CMF_NORI: cd ../O-RAN_CMF_NORI && ./install.sh):
#
#   1. the xApps xappmro, xappmlb, xappml, xappfocused and xappattacker
#      (dms_cli uninstall) and their registrations in the appmgr;
#   2. the SDL Observer (deployment and service in ricplt) and its mTLS secrets
#      iacm-evidence-tls and sdl-observer-tls;
#   3. the Conflict Manager (Helm release r4-conflictmgr in ricplt);
#   4. the CM tables in SDL ({conflictmgr.*}, including the Parameter Groups,
#      which the next CM seeds again) and the observed load ({kpimon}*).
#
# Kept: the Near-RT RIC itself, the images in the local registry and the
# onboarded xApp charts (install.sh replaces them; dms_cli cannot delete a
# chart), nori-cmf in ns-3 (the same file in O-RAN_CMF_NORI), the results in
# results/ and the CSV files of the CM in /var/lib/conflictmgr/results.
#
# The release r4-conflictmgr and the xApps xappmro and xappmlb have the same
# names in O-RAN_CMF_NORI: they are removed whichever project installed them.
# To install this experiment again: ./install.sh
#
# Usage:
#   ./uninstall.sh              # shows what will be removed and asks
#   ./uninstall.sh --yes        # no question
#   ./uninstall.sh --dry-run    # only shows what would be removed
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
PROJECT=O-RAN_IACM_NORI
OTHER=$(dirname "$ROOT")/O-RAN_CMF_NORI
XAPP_NAMESPACE=ricxapp
PLT_NAMESPACE=ricplt
RELEASE=r4-conflictmgr
XAPPS="xappmro xappmlb xappml xappfocused xappattacker"
OBSERVER=1                      # this project installs the SDL Observer
SDL_PATTERNS="{conflictmgr.* {kpimon}*"
YES=0
DRY=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        -y|--yes) YES=1; shift ;;
        -n|--dry-run) DRY=1; shift ;;
        -h|--help) sed -n '2,/^set /{/^#/p}' "$0"; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
done

# With pipefail, a reader that stops early (grep -q, head) makes the writer die of
# SIGPIPE and the pipeline fail: pipelines here read their whole input.
STEP=0
step() { STEP=$((STEP + 1)); echo; echo "[$(date +%H:%M:%S)] ===== $STEP. $* ====="; }
ok() { echo "  ok: $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

xapp_pods() { kubectl get pods -n $XAPP_NAMESPACE --no-headers 2>/dev/null | awk -v p="^$XAPP_NAMESPACE-$1-" '$1 ~ p {print $1}'; }
xapp_release() { helm ls -n $XAPP_NAMESPACE -q 2>/dev/null | awk -v x="$1" '$0 == x'; }
appmgr_ip() { kubectl get svc -n $PLT_NAMESPACE service-$PLT_NAMESPACE-appmgr-http -o jsonpath='{.spec.clusterIP}'; }
registered_xapps() { # names registered in the appmgr, one per line
    curl -sf -m 10 "http://$(appmgr_ip):8080/ric/v1/xapps" |
        python3 -c 'import json, sys; print("\n".join(x["name"] for x in json.load(sys.stdin)))'
}
sdl() { kubectl exec -n $PLT_NAMESPACE statefulset-$PLT_NAMESPACE-dbaas-server-0 -- sh -c "$1"; }
sdl_count() { # pattern -> number of keys
    sdl "redis-cli --scan --pattern '$1' | wc -l" 2>/dev/null | tr -d ' ' || echo "?"
}

# ---------------------------------------------------------------------------
step "Environment"
for c in kubectl helm dms_cli curl python3; do
    command -v $c >/dev/null || die "$c not found in PATH"
done
kubectl get ns $PLT_NAMESPACE >/dev/null 2>&1 || die "namespace $PLT_NAMESPACE not found: is the Near-RT RIC running?"
# An experiment in progress would lose its xApps and its CM in the middle of a run.
running=$(pgrep -af "run_experiment[.]sh|nori-cmf-default" | grep -v pgrep || true)
[[ -z "$running" ]] || die "an experiment is running, stop it first (Ctrl+C in its terminal):
$running"
ok "no experiment running"

# What is installed now: only that is removed.
present_xapps=""
for x in $XAPPS; do
    [[ -n "$(xapp_release "$x")$(xapp_pods "$x")" ]] && present_xapps+=" $x"
done
registered=$(registered_xapps 2>/dev/null | awk -v l=" $XAPPS " 'index(l, " " $0 " ")' | tr '\n' ' ' || true)
observer_objs=""
if [[ $OBSERVER -eq 1 ]]; then
    observer_objs=$(kubectl get deployment/deployment-$PLT_NAMESPACE-sdl-observer service/service-$PLT_NAMESPACE-sdl-observer \
        secret/iacm-evidence-tls secret/sdl-observer-tls -n $PLT_NAMESPACE -o name --ignore-not-found 2>/dev/null | tr '\n' ' ' || true)
fi
cm_release=$(helm ls -n $PLT_NAMESPACE -q 2>/dev/null | awk -v r=$RELEASE '$0 == r')
sdl_keys=""
for p in $SDL_PATTERNS; do sdl_keys+=" $p:$(sdl_count "$p")"; done

echo
echo "Will be removed from the Near-RT RIC ($PROJECT):"
echo "  xApps (ricxapp):            ${present_xapps:- none}"
echo "  appmgr registrations:       ${registered:-none}"
[[ $OBSERVER -eq 1 ]] && echo "  SDL Observer (ricplt):      ${observer_objs:-none}"
echo "  Conflict Manager (ricplt):  ${cm_release:-none}"
echo "  SDL keys:                  $sdl_keys"
echo "Kept: Near-RT RIC, registry images, onboarded charts, nori-cmf in ns-3, results."
if [[ $DRY -eq 1 ]]; then
    echo; echo "Dry run: nothing removed."
    exit 0
fi
if [[ $YES -eq 0 ]]; then
    read -r -p "Remove? [y/N] " answer
    [[ $answer =~ ^[yYsS]$ ]] || { echo "Nothing removed."; exit 0; }
fi

# ---------------------------------------------------------------------------
step "xApps"
for x in $present_xapps; do
    dms_cli uninstall "$x" $XAPP_NAMESPACE >/dev/null 2>&1 || helm uninstall "$x" -n $XAPP_NAMESPACE >/dev/null 2>&1 || true
    for _ in $(seq 1 120); do [[ -z "$(xapp_pods "$x")" ]] && break; sleep 1; done
    [[ -z "$(xapp_pods "$x")$(xapp_release "$x")" ]] || die "$x still installed: kubectl get pods -n $XAPP_NAMESPACE"
    ok "$x"
done
[[ -n "$present_xapps" ]] || ok "none installed"

# A pod removed by dms_cli uninstall stays registered in the appmgr; the rtmgr keeps
# pushing routes to its missing endpoint and the submgr stalls (README, known issues).
for x in $registered; do
    curl -sf -m 10 -X POST -H 'Content-Type: application/json' \
        -d "{\"appName\":\"$x\",\"appInstanceName\":\"$x\"}" "http://$(appmgr_ip):8080/ric/v1/deregister" >/dev/null ||
        die "could not deregister $x from the appmgr"
    ok "$x deregistered from the appmgr"
done

if [[ $OBSERVER -eq 1 ]]; then
    step "SDL Observer"
    if [[ -n "$observer_objs" ]]; then
        # shellcheck disable=SC2086 # resource names
        kubectl delete -n $PLT_NAMESPACE $observer_objs --ignore-not-found >/dev/null
        kubectl wait --for=delete pod -n $PLT_NAMESPACE -l app=$PLT_NAMESPACE-sdl-observer --timeout=120s >/dev/null 2>&1 || true
        ok "$observer_objs"
    else
        ok "not installed"
    fi
fi

step "Conflict Manager"
if [[ -n "$cm_release" ]]; then
    helm uninstall $RELEASE -n $PLT_NAMESPACE >/dev/null
    kubectl wait --for=delete pod -n $PLT_NAMESPACE -l app=$PLT_NAMESPACE-conflictmgr --timeout=120s >/dev/null 2>&1 || true
    ok "Helm release $RELEASE removed"
else
    ok "not installed"
fi

step "SDL tables"
for p in $SDL_PATTERNS; do
    sdl "redis-cli --scan --pattern '$p' | xargs -r redis-cli del >/dev/null"
    ok "$p ($(sdl_count "$p") left)"
done

# ---------------------------------------------------------------------------
step "Check"
left=""
for x in $XAPPS; do [[ -z "$(xapp_pods "$x")$(xapp_release "$x")" ]] || left+=" $x"; done
[[ -z "$(helm ls -n $PLT_NAMESPACE -q 2>/dev/null | awk -v r=$RELEASE '$0 == r')" ]] || left+=" $RELEASE"
[[ $OBSERVER -eq 0 || -z "$(kubectl get deployment deployment-$PLT_NAMESPACE-sdl-observer -n $PLT_NAMESPACE -o name --ignore-not-found 2>/dev/null)" ]] ||
    left+=" sdl-observer"
[[ -z "$left" ]] || die "still installed:$left"
ok "$PROJECT removed from the Near-RT RIC"

echo
echo "Done. To install an experiment:"
echo "  cd $OTHER && ./install.sh"
echo "  cd $ROOT && ./install.sh     # this one again"
