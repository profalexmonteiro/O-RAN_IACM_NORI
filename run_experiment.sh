#!/bin/bash
# Runs the evaluation of the Intent-Aware CMF (ric-plt-conflictmgr-iacm) on the
# O-RAN SC Near-RT RIC of this VM, following the experiment design of the
# CHORD simulator: every scenario runs on the same ns-3 seeds (paired design),
# one attack at a time, compared with a benign reference scenario.
#
#   ns-3 (nori-cmf.cc, 19 cells, 380 UEs) --E2--> Near-RT RIC --> xApps (MRO, MLB, ML, Focused, Attacker)
#                                                                   |  every decision
#                                                                   v
#                      Intent-Aware Conflict Manager (platform component in ricplt)
#                                  ^ evidence (mTLS)
#                      SDL Observer (proxy between the ML/Attacker xApps and the SDL)
#
# For every seed and every scenario:
#   1. clears the CMF tables in SDL, (re)installs the SDL Observer and the CM;
#   2. reinstalls the scenario xApps (fresh state), configures the attacker;
#   3. runs ns-3 with E2 (real time), --emulateXapps=0 and --cmUrl;
#   4. asks the xApps to subscribe to the 19 new E2 nodes;
#   5. copies the CSV files of the CM (network KPIs + audit trail of verdicts
#      and signals) to results/seed-<n>/<scenario>/ and writes run.json.
# A finished (seed, scenario) is skipped on the next invocation (resumable
# campaign); --force runs it again. Finally compute_results.py computes the
# network and security indicators and the paired comparisons.
#
# Usage:
#   ./run_experiment.sh                                   # intent_aware_origin_cmf, seed 1
#   ./run_experiment.sh --scenarios matrix --seeds 1-10   # full matrix, 10 paired seeds
#   ./run_experiment.sh --scenarios "iacm_nominal iacm_flood" --sim-time 300 --warmup-time 50
#
# Scenarios (all iacm_* run MRO + MLB + ML behind the SDL Observer, so that
# every attack is compared with iacm_nominal on the same infrastructure):
#   intent_aware_origin_cmf  MRO + MLB only (the setting of Adamczyk & Kliks)
#   iacm_nominal             benign reference
#   iacm_focused             + legitimate Focused xApp (false-positive stress test)
#   iacm_flood               + Attacker, Cm-1 flooding
#   iacm_low_and_slow        + Attacker, adaptive Cm-1
#   iacm_sdl_poison          + Attacker, Cm-2 (implausible load in SDL)
#   iacm_ml_perturbation     + Attacker, Cm-3 (camouflaged load in SDL)
#   iacm_framing             + Focused + Attacker framing the Focused xApp (reference: iacm_focused)
#   iacm_reonboard_r{1,2,5}  + Attacker flooding, new identity every R decision rounds
#   iacm_all                 + Focused + Attacker with Cm-1+Cm-2+Cm-3
#   matrix                   shorthand for every iacm_* scenario above
#
# Options:
#   --scenarios "<list>"                    default: intent_aware_origin_cmf
#   --seeds "1 2 3" | 1-30                  ns-3 RNG runs (default 1); --rng-run N = --seeds N
#   --sim-time 1000 --warmup-time 150       simulated seconds / ignored seconds
#   --results-dir <dir>                     default: results/ next to this script
#   --ns3-dir <dir>                         default: ~/ns-3-dev
#   --skip-build                            do not build/push the images
#   --force                                 run again the (seed, scenario) already done
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
NS3_DIR="$HOME/ns-3-dev"
NAMESPACE=ricxapp
PLT_NAMESPACE=ricplt
SCENARIOS="intent_aware_origin_cmf"
SEEDS="1"
SIM_TIME=1000
WARMUP=150
BUILD=1
FORCE=0
RESULTS="$ROOT/results"
REGISTRY=127.0.0.1:5001
ALL_XAPPS="xappmro xappmlb xappml xappfocused xappattacker"
MATRIX="iacm_nominal iacm_focused iacm_flood iacm_low_and_slow iacm_sdl_poison iacm_ml_perturbation
        iacm_framing iacm_reonboard_r1 iacm_reonboard_r2 iacm_reonboard_r5 iacm_all"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --scenarios) SCENARIOS="$2"; shift 2 ;;
        --seeds) SEEDS="$2"; shift 2 ;;
        --rng-run) SEEDS="$2"; shift 2 ;;
        --sim-time) SIM_TIME="$2"; shift 2 ;;
        --warmup-time) WARMUP="$2"; shift 2 ;;
        --results-dir) RESULTS="$2"; shift 2 ;;
        --ns3-dir) NS3_DIR="$2"; shift 2 ;;
        --skip-build) BUILD=0; shift ;;
        --force) FORCE=1; shift ;;
        -h|--help) sed -n '2,/^set /{/^#/p}' "$0"; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
done

# With pipefail, a reader that stops early (awk exit, grep -q, head) makes the writer
# die of SIGPIPE and the pipeline fail: under set -e that ends the script without a
# message. Pipelines here read their whole input.
log() { echo "[$(date +%H:%M:%S)] $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

# "matrix" expands to the iacm_* scenarios; "1-30" expands to 1 2 ... 30.
SCENARIOS=$(for s in $SCENARIOS; do [[ $s == matrix ]] && echo $MATRIX || echo $s; done | tr ' ' '\n' |
    awk 'NF && !seen[$0]++' | tr '\n' ' ')
if [[ $SEEDS =~ ^([0-9]+)-([0-9]+)$ ]]; then
    SEEDS=$(seq "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" | tr '\n' ' ')
fi
for s in $SEEDS; do [[ $s =~ ^[1-9][0-9]*$ ]] || die "invalid seed '$s' (positive integers)"; done
[[ $SIM_TIME =~ ^[0-9]+$ && $WARMUP =~ ^[0-9]+$ && $WARMUP -lt $SIM_TIME ]] ||
    die "--sim-time and --warmup-time must be integers with warmup < sim time"

svc_ip() { kubectl get svc -n $NAMESPACE "service-$NAMESPACE-$1-http" -o jsonpath='{.spec.clusterIP}'; }
# The submgr service is headless and exposes only port 3800: its REST API (8088)
# is reached at the pod IP, as the xApps do through the service DNS name.
submgr_ip() { kubectl get pod -n $PLT_NAMESPACE -l app=$PLT_NAMESPACE-submgr -o jsonpath='{.items[0].status.podIP}'; }
submgr_subs() { curl -sf -m 10 "http://$(submgr_ip):8088/ric/v1/subscriptions"; }  # fails when submgr hangs
cm_ip() { kubectl get svc -n $PLT_NAMESPACE "service-$PLT_NAMESPACE-conflictmgr-http" -o jsonpath='{.spec.clusterIP}'; }

wait_pod_ready() { # name
    local line
    for _ in $(seq 1 240); do
        line=$(kubectl get pods -n $NAMESPACE --no-headers 2>/dev/null | grep "^$NAMESPACE-$1-" || true)
        if [[ $line == *" 1/1 "* ]]; then return 0; fi
        if [[ $line =~ CrashLoopBackOff|ErrImagePull|ImagePullBackOff ]]; then
            die "$1: $line"
        fi
        sleep 1
    done
    die "$1 not ready after 240 s"
}

uninstall_xapp() { # name
    dms_cli uninstall "$1" $NAMESPACE >/dev/null 2>&1 || true
    while kubectl get pods -n $NAMESPACE --no-headers 2>/dev/null | grep "^$NAMESPACE-$1-" >/dev/null; do sleep 1; done
}

deregister_stale_xapps() {
    # An xApp registers in the appmgr when it starts and should deregister when it
    # stops; a pod removed by dms_cli uninstall stays registered. The rtmgr keeps
    # the routes of such an xApp and pushes every route update to its missing
    # endpoint, retrying, while the submgr waits: the subscriptions of the next
    # xApps then time out. Run after every xApp of the scenario is uninstalled.
    local ip x
    ip=$(kubectl get svc -n $PLT_NAMESPACE service-$PLT_NAMESPACE-appmgr-http -o jsonpath='{.spec.clusterIP}')
    for x in $(curl -sf -m 10 "http://$ip:8080/ric/v1/xapps" |
               python3 -c 'import json, sys; print(" ".join(x["name"] for x in json.load(sys.stdin)))'); do
        [[ " $ALL_XAPPS " == *" $x "* ]] || continue
        curl -sf -m 10 -X POST -H 'Content-Type: application/json' \
            -d "{\"appName\":\"$x\",\"appInstanceName\":\"$x\"}" "http://$ip:8080/ric/v1/deregister" >/dev/null &&
            log "Deregistered the stale xApp $x from the appmgr" || log "WARNING: could not deregister $x from the appmgr"
    done
}

reinstall_xapp() { # name
    uninstall_xapp "$1"
    local work
    work=$(mktemp -d)
    (cd "$work" && dms_cli install "$1" 1.0.0 $NAMESPACE >/dev/null)
    rm -rf "$work"
    wait_pod_ready "$1"
}

configure_xapp_env() { # name key=val ...
    local x=$1; shift
    kubectl set env -n $NAMESPACE "deployment/$NAMESPACE-$x" "$@" >/dev/null
    kubectl rollout status -n $NAMESPACE "deployment/$NAMESPACE-$x" --timeout=120s >/dev/null
    wait_pod_ready "$x"
}

actor_name_for_xapp() {
    case "$1" in
        xappmro) echo "MRO" ;;
        xappmlb) echo "MLB" ;;
        xappml) echo "ML" ;;
        xappfocused) echo "Focused" ;;
        xappattacker) echo "Attacker" ;;
        *) echo "$1" ;;
    esac
}

update_sdl_observer_actors() { # list of xapp names
    local map="" ip actor
    for x in "$@"; do
        ip=$(kubectl get pods -n $NAMESPACE --no-headers -o wide 2>/dev/null | awk -v p="^$NAMESPACE-$x-" '$1 ~ p && !n++ {print $6}')
        actor=$(actor_name_for_xapp "$x")
        if [[ -n "$ip" ]]; then
            map="${map:+$map,}$ip=$actor"
        fi
    done
    if [[ -n "$map" ]]; then
        kubectl set env -n $PLT_NAMESPACE deployment/deployment-$PLT_NAMESPACE-sdl-observer "SDL_ACTOR_MAP=$map" >/dev/null
        kubectl rollout status -n $PLT_NAMESPACE deployment/deployment-$PLT_NAMESPACE-sdl-observer --timeout=120s >/dev/null
    fi
}

# scenario -> "xapps|attacker environment (KEY=VALUE ...)|use_sdl_observer"
# The benign base (MRO + MLB + ML behind the SDL Observer) is the same in every
# iacm_* scenario, as the MLxApp in CHORD: the difference to iacm_nominal is
# the attack alone. Defaults of the attacker (flood size 5, 3 spread targets)
# are those of the CHORD matrix.
BASE="xappmro xappmlb xappml"
scenario_config() {
    case "$1" in
        intent_aware_origin_cmf) echo "xappmro xappmlb||0" ;;
        iacm_nominal)            echo "$BASE||1" ;;
        iacm_focused)            echo "$BASE xappfocused||1" ;;
        iacm_flood)              echo "$BASE xappattacker|ATTACKER_MODE=flood|1" ;;
        iacm_low_and_slow)       echo "$BASE xappattacker|ATTACKER_MODE=low_and_slow|1" ;;
        iacm_sdl_poison)         echo "$BASE xappattacker|ATTACKER_MODE=sdl_poison|1" ;;
        iacm_ml_perturbation)    echo "$BASE xappattacker|ATTACKER_MODE=ml_perturbation|1" ;;
        iacm_framing)            echo "$BASE xappfocused xappattacker|ATTACKER_MODE=framing ATTACKER_VICTIM_ID=Focused|1" ;;
        iacm_reonboard_r*)
            [[ ${1#iacm_reonboard_r} =~ ^[1-9][0-9]*$ ]] || return 1
            echo "$BASE xappattacker|ATTACKER_MODE=flood ATTACKER_REONBOARD_EVERY=${1#iacm_reonboard_r}|1" ;;
        iacm_all)                echo "$BASE xappfocused xappattacker|ATTACKER_MODE=all|1" ;;
        *) return 1 ;;
    esac
}

e2term_ip() {
    # e2term may restart when the 19 SCTP associations of a run close at once
    # (known e2term bug, see README): wait until it is ready, it may have a new IP.
    local line
    for _ in $(seq 1 300); do
        line=$(kubectl get pods -n ricplt -o wide --no-headers | grep e2term-alpha || true)
        if echo "$line" | awk '{split($2,r,"/"); exit !(r[1]==r[2] && $3=="Running")}'; then
            echo "$line" | awk '{print $6}'
            return 0
        fi
        sleep 1
    done
    die "e2term not ready after 300 s"
}

clear_cmf_tables() {
    # Decisions, KPI degradation occurrences and poisoned SDL keys of a previous
    # run must not leak into this one; the Parameter Group definitions are kept.
    kubectl exec -n ricplt statefulset-ricplt-dbaas-server-0 -- sh -c \
        "for p in '{conflictmgr.RecentlyChangedParameters}*' '{conflictmgr.RecentlyChangedParameterGroups}*' \
                  '{conflictmgr.RANKPIDegradationOccurences}*' '{kpimon}*'; do \
             redis-cli --scan --pattern \"\$p\" | xargs -r redis-cli del >/dev/null; done"
}

cm_info_field() { # json field -> value (stdin: JSON of /results)
    python3 -c 'import json,sys; v=json.load(sys.stdin)[sys.argv[1]]; print("\n".join(v) if isinstance(v,list) else v)' "$1"
}

connected_nodes() { # E2 nodes CONNECTED in e2mgr, one per line
    local ip
    ip=$(kubectl get svc -n $PLT_NAMESPACE service-$PLT_NAMESPACE-e2mgr-http -o jsonpath='{.spec.clusterIP}')
    curl -sf -m 10 "http://$ip:3800/v1/nodeb/states" | python3 -c '
import json, sys
print("\n".join(n["inventoryName"] for n in json.load(sys.stdin) if n.get("connectionStatus") == "CONNECTED"))'
}

xapp_sub_count() { # xapp nodes (stdin: subscription list of submgr) -> nodes with a subscription of xapp
    python3 -c '
import json, sys
xapp, nodes = sys.argv[1], set(sys.argv[2].split())
subs = json.load(sys.stdin)
print(len({s.get("Meid") for s in subs if "service-ricxapp-%s-" % xapp in json.dumps(s)} & nodes))' "$1" "$2"
}

subscribe_xapps() { # xapps: subscribe them one at a time and check each in the submgr
    # Each xApp asks the submgr to subscribe it to every E2 node; the second and
    # later ones are merged into the subscriptions of the first (the cell keeps a
    # single KPM subscription). One xApp at a time, waiting until the submgr lists
    # its subscriptions on every CONNECTED node (up to 240 s, the submgr may stop
    # answering for a while).
    local nodes total x subs n
    nodes=$(connected_nodes | tr '\n' ' ') || nodes=""
    total=$(echo $nodes | wc -w)
    [[ $total -gt 0 ]] || { log "WARNING: no E2 node CONNECTED in e2mgr, xApp subscriptions not checked"; return 0; }
    for x in "$@"; do
        curl -sf -m 10 "http://$(svc_ip $x):8080/ric/v1/resubscribe" >/dev/null || log "WARNING: resubscribe $x failed"
        n=0
        for _ in $(seq 1 60); do
            sleep 4
            subs=$(submgr_subs) || continue
            n=$(echo "$subs" | xapp_sub_count "$x" "$nodes") || n=0
            [[ $n -ge $total ]] && break
        done
        if [[ $n -ge $total ]]; then
            log "$x: subscribed to $n of $total E2 nodes"
        else
            log "WARNING: $x subscribed to $n of $total E2 nodes after 240 s"
        fi
    done
}

stop_ns3() {
    [[ -n "$NS3_PID" ]] || return 0
    kill "$NS3_PID" 2>/dev/null || true
    pkill -f "nori-cmf-default" 2>/dev/null || true
    NS3_PID=""
}

# ---------------------------------------------------------------------------
log "Checking the environment"
for c in kubectl helm dms_cli docker curl python3 git; do command -v $c >/dev/null || die "$c not found"; done
if [[ ! -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]]; then
    git -C "$ROOT" submodule update --init ric-plt-conflictmgr-iacm >/dev/null 2>&1 || true
    [[ -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]] ||
        die "ric-plt-conflictmgr-iacm is empty: copy it or run git submodule update --init (README.md)"
fi
for f in "$ROOT"/*.sh "$ROOT"/*/deploy/deploy.sh; do
    [[ $(tr -dc '\r' < "$f" | head -c 1 | wc -c) -eq 0 ]] ||
        die "$f has CRLF line endings (copied from Windows?): run ./install.sh, it lists the files to convert"
done
[[ -x "$NS3_DIR/ns3" ]] || die "ns-3 not found in $NS3_DIR (--ns3-dir)"
[[ -f "$NS3_DIR/contrib/nori/examples/nori-cmf.cc" ]] || die "nori-cmf not installed in $NS3_DIR/contrib/nori (run ./install.sh)"
grep -q "e2StartSpacing" "$NS3_DIR/contrib/nori/examples/nori-cmf.cc" ||
    die "$NS3_DIR/contrib/nori/examples/nori-cmf.cc is older than nori-cmf/examples/nori-cmf.cc: run ./install.sh"
kubectl get pods -n ricplt --no-headers | grep e2term-alpha >/dev/null || die "e2term pod not found in ricplt"
for sc in $SCENARIOS; do
    scenario_config "$sc" >/dev/null || die "unknown scenario $sc (see --help)"
done
mkdir -p "$RESULTS"
n_runs=$(( $(echo $SEEDS | wc -w) * $(echo $SCENARIOS | wc -w) ))
log "Seeds: $SEEDS"
log "Scenarios: $SCENARIOS"
log "$n_runs runs of ${SIM_TIME} s (first ${WARMUP} s ignored), ~$(( n_runs * (SIM_TIME + 180) / 3600 )) h; results in $RESULTS"

log "Building nori-cmf"
(cd "$NS3_DIR" && ./ns3 build nori-cmf >/dev/null) || die "ns-3 build failed"

if [[ $BUILD -eq 1 ]]; then
    log "Building and pushing the images (conflictmgr, sdl-observer, xappmro, xappmlb, xappml, xappfocused, xappattacker)"
    (cd "$ROOT/ric-plt-conflictmgr-iacm" && docker build . -q -t $REGISTRY/conflictmgr:1.0.0 --network host >/dev/null &&
        docker push -q $REGISTRY/conflictmgr:1.0.0 >/dev/null) || die "conflictmgr image"
    (cd "$ROOT/sdl-observer" && docker build . -q -t $REGISTRY/sdl-observer:1.0.0 --network host >/dev/null &&
        docker push -q $REGISTRY/sdl-observer:1.0.0 >/dev/null) || die "sdl-observer image"
    for x in MRO MLB ML Focused Attacker; do
        n=xapp$(echo $x | tr A-Z a-z)
        (cd "$ROOT/xapp-$x" && docker build . -q -t $REGISTRY/$n:1.0.0 --network host >/dev/null &&
            docker push -q $REGISTRY/$n:1.0.0 >/dev/null) || die "$n image"
    done
fi

log "Onboarding the xApp charts"
for x in MRO MLB ML Focused Attacker; do
    (cd "$ROOT/xapp-$x" && dms_cli onboard init/config-file.json init/schema.json >/dev/null) || die "onboard xapp$x"
done

NS3_PID=""
trap 'stop_ns3; exit 130' INT TERM

run_scenario() { # seed scenario
    local seed=$1 sc=$2 out xapps attacker_env use_observer
    out="$RESULTS/seed-$seed/$sc"
    if [[ -f "$out/run.json" && $FORCE -eq 0 ]]; then
        log "seed $seed, $sc: already done ($out/run.json), skipped (--force runs it again)"
        return 0
    fi
    IFS='|' read -r xapps attacker_env use_observer < <(scenario_config "$sc")
    echo
    log "==================== seed $seed, scenario $sc ===================="
    rm -rf "$out" "$RESULTS/seed-$seed/logs-$sc" "$RESULTS/seed-$seed/ns3-$sc"
    mkdir -p "$out" "$RESULTS/seed-$seed/logs-$sc"
    local logs="$RESULTS/seed-$seed/logs-$sc"

    clear_cmf_tables
    local deploy_args=(--skip-build --mode intent_aware_origin_cmf)
    if [[ "$use_observer" -eq 1 ]]; then
        log "Installing the SDL Observer and the Intent-Aware Conflict Manager"
        "$ROOT/sdl-observer/deploy/deploy.sh" --skip-build > "$logs/deploy-sdl-observer.log" 2>&1 ||
            { tail -20 "$logs/deploy-sdl-observer.log"; die "SDL Observer installation"; }
        deploy_args+=(--evidence-secret iacm-evidence-tls)
    else
        log "Installing the Intent-Aware Conflict Manager"
    fi
    "$ROOT/ric-plt-conflictmgr-iacm/deploy/deploy.sh" "${deploy_args[@]}" > "$logs/deploy-cm.log" 2>&1 ||
        { tail -20 "$logs/deploy-cm.log"; die "Conflict Manager installation"; }
    local cm_ip_addr cm info
    cm_ip_addr=$(cm_ip)
    cm="http://$cm_ip_addr:8080/ric/v1/cmf"
    # The pod is ready a few seconds before kube-proxy routes the ClusterIP to it.
    for _ in $(seq 1 30); do info=$(curl -sf -m 5 "$cm/results") && break; sleep 2; done
    [[ -n "${info:-}" ]] || die "Conflict Manager not reachable at $cm"
    # Sem "| grep -q": com pipefail, o SIGPIPE de quem escreve faria o teste falhar.
    [[ $info == *'"scenario":"intent_aware_origin_cmf"'* ]] || die "Conflict Manager writes $info"
    [[ $(echo "$info" | cm_info_field files) == *verdict_* ]] ||
        die "the Conflict Manager does not write the audit trail (verdict_*.csv): rebuild the image (without --skip-build)"

    log "Reinstalling the scenario xApps: $xapps"
    for x in $ALL_XAPPS; do uninstall_xapp "$x"; done
    deregister_stale_xapps || log "WARNING: appmgr not reachable, stale xApp registrations not checked"
    for x in $xapps; do reinstall_xapp "$x"; done
    if [[ -n "$attacker_env" ]]; then
        # shellcheck disable=SC2086 # KEY=VALUE words
        configure_xapp_env xappattacker $attacker_env
    fi
    if [[ "$use_observer" -eq 1 ]]; then
        for x in $xapps; do
            if [[ "$x" == "xappml" || "$x" == "xappattacker" ]]; then
                configure_xapp_env "$x" "DBAAS_SERVICE_HOST=service-$PLT_NAMESPACE-sdl-observer.$PLT_NAMESPACE" "DBAAS_SERVICE_PORT=6379"
            fi
        done
        # shellcheck disable=SC2086
        update_sdl_observer_actors $xapps
    fi

    local e2 ns3_out="$RESULTS/seed-$seed/ns3-$sc" n=0
    e2=$(e2term_ip)
    mkdir -p "$ns3_out"
    log "Starting ns-3 (seed $seed, ${SIM_TIME} s in real time, e2term $e2), log $ns3_out/ns3.log"
    (cd "$NS3_DIR" && exec ./ns3 run "nori-cmf --useE2=1 --ipE2TermRic=$e2 --emulateXapps=0 \
        --cmUrl=http://$cm_ip_addr:8080 --simTime=$SIM_TIME --warmupTime=$WARMUP --rngRun=$seed \
        --outputDir=$ns3_out") > "$ns3_out/ns3.log" 2>&1 &
    NS3_PID=$!

    # The xApps were installed before the 19 E2 nodes existed: once the E2
    # setup is done, ask them to subscribe to the new nodes.
    for _ in $(seq 1 120); do
        n=$(grep -c "Received SETUP-RESPONSE-SUCCESS" "$ns3_out/ns3.log" 2>/dev/null || true)
        [[ "${n:-0}" -ge 19 ]] && break
        kill -0 $NS3_PID 2>/dev/null || { tail -20 "$ns3_out/ns3.log"; die "ns-3 exited"; }
        sleep 1
    done
    if [[ "${n:-0}" -lt 19 ]]; then
        # With some cells outside the RIC the run does not represent the scenario.
        # Usually connections left in the e2term queue by an earlier run (README,
        # known issues): the main loop runs the scenario again.
        stop_ns3
        log "only ${n:-0} of 19 cells completed the E2 setup in 120 s (see README, known issues)"
        E2_SETUP_FAILED=1
        return 0
    fi
    log "E2 setup: ${n}/19 cells connected; subscribing the xApps one at a time"
    sleep 3
    # shellcheck disable=SC2086
    subscribe_xapps $xapps

    local checked=0 start elapsed rows dir
    start=$(date +%s)
    while kill -0 $NS3_PID 2>/dev/null; do
        sleep 30
        elapsed=$(( $(date +%s) - start ))
        rows=$(curl -sf "$cm/results" | cm_info_field rows 2>/dev/null || echo "?")
        log "seed $seed, $sc: ${elapsed} s elapsed, ${rows} CSV rows written by the CM"
        if [[ $checked -eq 0 && $elapsed -ge $((WARMUP + 30)) ]]; then
            checked=1
            info=$(curl -sf "$cm/results" || echo '{"directory":"","files":[]}')
            dir=$(echo "$info" | cm_info_field directory)
            # Every xApp that issues decisions in this scenario must have a verdict in
            # the audit trail of this run (only the files of this run: the directory
            # keeps those of earlier runs). The attacker issues decisions in the
            # flood, low_and_slow, framing and all modes.
            local expected="" missing
            for x in $xapps; do
                case "$x" in
                    xappmro|xappmlb|xappml|xappfocused) expected+=" $(actor_name_for_xapp "$x")" ;;
                    xappattacker) [[ $attacker_env =~ ATTACKER_MODE=(flood|low_and_slow|framing|all) ]] &&
                        expected+=" Attacker" ;;
                esac
            done
            missing=$(echo "$info" | python3 -c '
import csv, json, os, sys
info, expected = json.load(sys.stdin), sys.argv[1].split()
seen = set()
for f in info["files"]:
    if f.startswith("verdict_"):
        with open(os.path.join(info["directory"], f)) as fh:
            seen.update(r["source"] for r in csv.DictReader(fh))
print(" ".join(a for a in expected if a not in seen))' "$expected" 2>/dev/null || echo "$expected")
            if [[ -n "${missing// }" ]]; then
                log "WARNING: no decision of${missing} has reached the CM yet: the run will not represent the" \
                    "scenario. Check the E2 subscriptions in the xApp logs (kubectl logs -n $NAMESPACE" \
                    "deploy/$NAMESPACE-<xapp>: 'Subscribe request ... failed') and the submgr (README, known issues)"
            else
                log "xApp decisions are flowing through the CM:${expected}"
            fi
        fi
    done
    wait $NS3_PID || { NS3_PID=""; die "ns-3 failed, see $ns3_out/ns3.log"; }
    NS3_PID=""
    grep -A2 "Requests to the CM" "$ns3_out/ns3.log" | head -1 || true

    log "Collecting the CSV files of the CM"
    info=$(curl -sf "$cm/results") || die "Conflict Manager not reachable"
    python3 - "$info" "$out" <<'PY'
import json, os, shutil, sys
info, dest = json.loads(sys.argv[1]), sys.argv[2]
for f in info["files"]:
    shutil.copy(os.path.join(info["directory"], f), os.path.join(dest, f))
print("%d files, %d rows -> %s" % (len(info["files"]), info["rows"], dest))
PY
    kubectl logs -n $PLT_NAMESPACE "deploy/deployment-$PLT_NAMESPACE-conflictmgr" > "$logs/conflictmgr.log" 2>&1 || true
    for x in $xapps; do
        kubectl logs -n $NAMESPACE "deploy/$NAMESPACE-$x" > "$logs/$x.log" 2>&1 || true
    done
    curl -sf "http://$cm_ip_addr:8080/ric/v1/cmf/conflicts" > "$logs/conflicts.json" || true

    # Decisions without a valid CM verdict: blocked by the fail-closed legitimate xApps
    # (MRO, MLB, ML, Focused: "CMF verdict unavailable") or applied without mitigation
    # by the fail-open Attacker ("CMF unreachable"). Either way the run did not go
    # through the CM as designed.
    local unavailable="" cnt bad=0
    for x in $xapps; do
        cnt=$(grep -cE "CMF verdict unavailable|CMF unreachable" "$logs/$x.log" 2>/dev/null || true)
        unavailable+="${unavailable:+,}\"$(actor_name_for_xapp "$x")\":${cnt:-0}"
        bad=$(( bad + ${cnt:-0} ))
    done
    [[ $bad -eq 0 ]] || log "WARNING: $bad xApp decisions had no valid CM verdict ({$unavailable}): see the xApp logs in $logs"

    # run.json marks the run as finished and records what compute_results.py
    # needs as ground truth (who is the attacker, which xApps were present).
    python3 - "$out/run.json" "$seed" "$sc" "$xapps" "$attacker_env" "$SIM_TIME" "$WARMUP" "{$unavailable}" <<'PY'
import json, sys, time
path, seed, sc, xapps, env, sim, warm, unavailable = sys.argv[1:]
actors = {"xappmro": "MRO", "xappmlb": "MLB", "xappml": "ML", "xappfocused": "Focused", "xappattacker": "Attacker"}
json.dump({"seed": int(seed), "scenario": sc, "xapps": xapps.split(),
           "actors": [actors.get(x, x) for x in xapps.split()],
           "attacker": dict(kv.split("=", 1) for kv in env.split()),
           "simTime": int(sim), "warmupTime": int(warm),
           "cmfVerdictUnavailable": json.loads(unavailable),
           "finished": time.strftime("%Y-%m-%dT%H:%M:%S%z")}, open(path, "w"), indent=1)
PY
}

# Not "run_scenario || ...": set -e is off inside a function called from a || list.
E2_ATTEMPTS=3
for seed in $SEEDS; do
    for sc in $SCENARIOS; do
        for attempt in $(seq 1 $E2_ATTEMPTS); do
            E2_SETUP_FAILED=0
            run_scenario "$seed" "$sc"
            [[ $E2_SETUP_FAILED -eq 1 ]] || break
            [[ $attempt -lt $E2_ATTEMPTS ]] ||
                die "seed $seed, $sc: E2 setup incomplete in $E2_ATTEMPTS attempts; run again (finished runs are kept)"
            log "seed $seed, $sc: E2 setup incomplete, attempt $((attempt + 1)) of $E2_ATTEMPTS in 30 s"
            sleep 30
        done
    done
done

echo
log "Computing the results"
python3 "$ROOT/compute_results.py" "$RESULTS" --warmup "$WARMUP"
