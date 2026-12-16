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
#   3. runs ns-3 with E2 (real time) and --cmUrl (nori-cmf: --emulateXapps=0);
#   4. asks the xApps to subscribe to the 19 new E2 nodes;
#   5. copies the CSV files of the CM (network KPIs + audit trail of verdicts
#      and signals) to results/seed-<n>/<scenario>/ and writes run.json.
# Finally compute_results.py computes the network and security indicators and
# the paired comparisons.
#
# Resumable campaign: results/campaign.json records the campaign and the run in
# progress. If an earlier campaign is found (power loss, VM crash, Ctrl-C), the
# script shows what was done and asks: continue where it stopped (finished runs
# are kept, the interrupted one runs again from its start) or start from zero
# (the earlier results are moved to results-archive-<date>/). A run is finished
# when its run.json exists; it is valid when ns-3 lost at most --max-cm-loss % of
# its requests to the CM (otherwise it runs again, e.g. VM overloaded).
#
# Usage:
#   ./run_experiment.sh                                   # intent_aware_origin_cmf, seed 1
#   ./run_experiment.sh --scenarios matrix --seeds 1-10   # full matrix, 10 paired seeds
#   ./run_experiment.sh --scenarios "iacm_nominal iacm_flood" --sim-time 300 --warmup-time 50
#   ./run_experiment.sh --ns3-program nori-cmf-5gLena --n-ue 19 --sim-time 120 --warmup-time 20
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
#   --ns3-program nori-cmf|nori-cmf-5gLena  RAN model (default nori-cmf):
#                                           nori-cmf         analytical model, 380 UEs, keeps up with
#                                                            real time (the experiment of the paper)
#                                           nori-cmf-5gLena  full 5G-LENA stack (PHY/MAC/RLC/PDCP/RRC/X2),
#                                                            38 UEs; runs at ~0.04-0.08x real time, so
#                                                            --sim-time 120 takes 25-50 min per run;
#                                                            no admission control (no call blockades)
#   --n-ue N                                UEs of the ns-3 program (default: the program's, 380 / 38)
#   --skip-build                            do not build/push the images
#   --resume | --restart                    earlier campaign: continue / start from zero, without asking
#                                           (without a terminal and without these: continue)
#   --force                                 run again the (seed, scenario) already done
#   --max-cm-loss 1                         % of ns-3 requests to the CM lost above which a run is not valid
#   --no-auto-recover                       stop on errors instead of repairing the cluster and resuming
#   --max-recoveries 3                      automatic recoveries in a row without a new finished run
#   --cm-values <file.yaml>                 Helm values of the Conflict Manager (repeatable), e.g. the
#                                           security section and controls.cmf.e2control (WP1/WP7)
#   --cm-transport "xappmro=e2control ..."  xApp -> CM transport, applied after each install with
#                                           ric-plt-conflictmgr-iacm/deploy/pki/attach-xapp.sh
#                                           (http = HTTPS + mTLS, e2control = E2 Control API);
#                                           xApps not listed keep plain HTTP
#   --e2term-guard                          close the direct xApp -> E2 Termination RMR path
#                                           (ric-plt-conflictmgr-iacm/deploy/e2term-guard): only the
#                                           CM sends RIC Control. Requires xappmro, xappmlb, xappml and
#                                           xappfocused =e2control in --cm-transport. Without it, a
#                                           guard left by an earlier campaign is removed.
#   --cm-pki <dir>                          mutual TLS for the CM clients of the host: ns-3 (nori-cmf,
#                                           certificate NS3) and this script (certificate Campaign) use
#                                           the mTLS port 8445; dir = ric-plt-conflictmgr-iacm/deploy/pki/out
#                                           (gen-pki.sh). Required when the CM values set
#                                           security.mode enforce (and ns-3 built with libssl-dev)
#   A campaign records these options ("security" in campaign.json and run.json):
#   runs with different security settings are never mixed in one campaign.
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
ON_PREVIOUS=""
AUTO_RECOVER=1
MAX_RECOVERIES=3
MAX_CM_LOSS=1
RESULTS="$ROOT/results"
CM_VALUES=()
CM_TRANSPORT_MAP=""
E2TERM_GUARD=0
CM_PKI=""
NS3_PROGRAM=nori-cmf
N_UE=""
REGISTRY=127.0.0.1:5001
# Imagens do IACM: <nome>-iacm:1.0.0. O O-RAN_CMF_NORI publica conflictmgr e
# xapp* no mesmo registro: nomes próprios evitam que um projeto troque a imagem
# do outro. Devem coincidir com image.name em xapp-*/init/config-file.json.
ALL_XAPPS="xappmro xappmlb xappml xappfocused xappattacker"
MATRIX="iacm_nominal iacm_focused iacm_flood iacm_low_and_slow iacm_sdl_poison iacm_ml_perturbation
        iacm_framing iacm_reonboard_r1 iacm_reonboard_r2 iacm_reonboard_r5 iacm_all"

ORIG_ARGS=("$@")
while [[ $# -gt 0 ]]; do
    case "$1" in
        --scenarios) SCENARIOS="$2"; shift 2 ;;
        --seeds) SEEDS="$2"; shift 2 ;;
        --rng-run) SEEDS="$2"; shift 2 ;;
        --sim-time) SIM_TIME="$2"; shift 2 ;;
        --warmup-time) WARMUP="$2"; shift 2 ;;
        --results-dir) RESULTS="$2"; shift 2 ;;
        --ns3-dir) NS3_DIR="$2"; shift 2 ;;
        --ns3-program) NS3_PROGRAM="$2"; shift 2 ;;
        --n-ue) N_UE="$2"; shift 2 ;;
        --skip-build) BUILD=0; shift ;;
        --force) FORCE=1; shift ;;
        --resume) ON_PREVIOUS=resume; shift ;;
        --restart) ON_PREVIOUS=restart; shift ;;
        --no-auto-recover) AUTO_RECOVER=0; shift ;;
        --max-recoveries) MAX_RECOVERIES="$2"; shift 2 ;;
        --max-cm-loss) MAX_CM_LOSS="$2"; shift 2 ;;
        --cm-values) CM_VALUES+=("$(readlink -f "$2")"); shift 2 ;;
        --cm-transport) CM_TRANSPORT_MAP="$2"; shift 2 ;;
        --e2term-guard) E2TERM_GUARD=1; shift ;;
        --cm-pki) CM_PKI=$(readlink -f "$2"); shift 2 ;;
        -h|--help) sed -n '2,/^set /{/^#/p}' "$0"; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
done

# ns-3 process of either program (pgrep/pkill pattern) and its binary.
NS3_PROC_RE="nori-cmf(-5gLena)?-default"
ns3_binary() { ls "$NS3_DIR"/build/contrib/nori/examples/ns3.*-"$NS3_PROGRAM"-default 2>/dev/null | head -1; }

# With pipefail, a reader that stops early (awk exit, grep -q, head) makes the writer
# die of SIGPIPE and the pipeline fail: under set -e that ends the script without a
# message. Pipelines here read their whole input.
log() { echo "[$(date +%H:%M:%S)] $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }     # may be repaired: the supervisor resumes
fatal() { echo "ERROR: $*" >&2; exit 2; }   # usage/installation: resuming would not help

# "matrix" expands to the iacm_* scenarios; "1-30" expands to 1 2 ... 30.
SCENARIOS=$(for s in $SCENARIOS; do [[ $s == matrix ]] && echo $MATRIX || echo $s; done | tr ' ' '\n' |
    awk 'NF && !seen[$0]++' | tr '\n' ' ')
if [[ $SEEDS =~ ^([0-9]+)-([0-9]+)$ ]]; then
    SEEDS=$(seq "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" | tr '\n' ' ')
fi
for s in $SEEDS; do [[ $s =~ ^[1-9][0-9]*$ ]] || fatal "invalid seed '$s' (positive integers)"; done
for f in "${CM_VALUES[@]}"; do [[ -f "$f" ]] || fatal "--cm-values: $f not found"; done
for kv in $CM_TRANSPORT_MAP; do
    [[ $kv =~ ^xapp[a-z]+=(http|e2control)$ && " $ALL_XAPPS " == *" ${kv%%=*} "* ]] ||
        fatal "--cm-transport: '$kv' (use <xapp>=http|e2control, xapp in: $ALL_XAPPS)"
done
if [[ $E2TERM_GUARD -eq 1 ]]; then
    # The guard rejects every rmr_rts to the e2term: a benign xApp still on the
    # HTTP path would lose all its controls. The Attacker keeps its direct path
    # (that is what the guard blocks).
    for x in xappmro xappmlb xappml xappfocused; do
        [[ " $CM_TRANSPORT_MAP " == *" $x=e2control "* ]] ||
            fatal "--e2term-guard requires $x=e2control in --cm-transport"
    done
fi
if [[ -n $CM_PKI ]]; then
    for f in ca.crt xapps/NS3/NS3.crt xapps/NS3/NS3.key xapps/Campaign/Campaign.crt xapps/Campaign/Campaign.key; do
        [[ -f $CM_PKI/$f ]] || fatal "--cm-pki: $CM_PKI/$f missing (deploy/pki/gen-pki.sh NS3=... Campaign=...)"
    done
    # The ns-3 programs only speak https when built with OpenSSL (libssl-dev).
    # A missing binary is built below and checked after the build.
    ns3_bin=$(ns3_binary)
    if [[ -n $ns3_bin ]] && [[ $(strings "$ns3_bin" | grep -c "https needs OpenSSL") -gt 0 ]]; then
        fatal "--cm-pki: $NS3_PROGRAM built without OpenSSL. Install libssl-dev, then rebuild: cd $NS3_DIR && ./ns3 configure --enable-examples && touch contrib/nori/examples/$NS3_PROGRAM.cc && ./ns3 build $NS3_PROGRAM"
    fi
fi
# enforce: every client of the CM needs a certificate. The Attacker is left out
# on purpose (unregistered xApp: its requests are refused).
if [[ ${#CM_VALUES[@]} -gt 0 ]] && grep -Eq '^\s*mode:\s*"?enforce"?\s*$' "${CM_VALUES[@]}"; then
    [[ -n $CM_PKI ]] || fatal "security.mode enforce in --cm-values requires --cm-pki (ns-3 and this script)"
    for x in xappmro xappmlb xappml xappfocused; do
        [[ " $CM_TRANSPORT_MAP " =~ \ $x=(http|e2control)\  ]] ||
            fatal "security.mode enforce requires $x in --cm-transport (http or e2control, both with mTLS)"
    done
fi
# Security profile of the campaign: "off", or the hash of the CM values plus the transports.
SECURITY_PROFILE=off
if [[ ${#CM_VALUES[@]} -gt 0 || -n "$CM_TRANSPORT_MAP" || $E2TERM_GUARD -eq 1 || -n $CM_PKI ]]; then
    SECURITY_PROFILE="values:$(cat "${CM_VALUES[@]}" /dev/null | sha256sum | cut -c1-12) transport:$(echo $CM_TRANSPORT_MAP | tr ' ' '\n' | sort | tr '\n' ' ' | sed 's/ $//')"
    [[ $E2TERM_GUARD -eq 0 ]] || SECURITY_PROFILE+=" e2term-guard"
    [[ -z $CM_PKI ]] || SECURITY_PROFILE+=" cm-mtls"
fi
CM_SVC_NAME="service-$PLT_NAMESPACE-conflictmgr-http.$PLT_NAMESPACE"
GUARD_YAML="$ROOT/ric-plt-conflictmgr-iacm/deploy/e2term-guard/daemonset.yaml"
[[ $SIM_TIME =~ ^[0-9]+$ && $WARMUP =~ ^[0-9]+$ && $WARMUP -lt $SIM_TIME ]] ||
    fatal "--sim-time and --warmup-time must be integers with warmup < sim time"
[[ $NS3_PROGRAM == nori-cmf || $NS3_PROGRAM == nori-cmf-5gLena ]] ||
    fatal "--ns3-program must be nori-cmf or nori-cmf-5gLena"
[[ -z $N_UE || $N_UE =~ ^[1-9][0-9]*$ ]] || fatal "--n-ue must be a positive integer"
# RAN of the campaign, recorded like the security settings: runs of different
# RAN models (or UE counts) are never mixed in one campaign. "nori-cmf" alone is
# also what campaigns from before this option recorded (nothing).
RAN_PROFILE="$NS3_PROGRAM${N_UE:+ nUe=$N_UE}"
[[ $MAX_CM_LOSS =~ ^[0-9]+$ ]] || fatal "--max-cm-loss must be an integer (percent)"
[[ $MAX_RECOVERIES =~ ^[0-9]+$ ]] || fatal "--max-recoveries must be an integer"

svc_ip() { kubectl get svc -n $NAMESPACE "service-$NAMESPACE-$1-http" -o jsonpath='{.spec.clusterIP}'; }
# The submgr service is headless and exposes only port 3800: its REST API (8088)
# is reached at the pod IP, as the xApps do through the service DNS name.
submgr_ip() { kubectl get pod -n $PLT_NAMESPACE -l app=$PLT_NAMESPACE-submgr -o jsonpath='{.items[0].status.podIP}'; }
submgr_subs() { curl -sf -m 10 "http://$(submgr_ip):8088/ric/v1/subscriptions"; }  # fails when submgr hangs
cm_ip() { kubectl get svc -n $PLT_NAMESPACE "service-$PLT_NAMESPACE-conflictmgr-http" -o jsonpath='{.spec.clusterIP}'; }
# REST base of the CM for this script and ns-3: plain HTTP, or with --cm-pki the
# mTLS port, addressed by the name in the CM certificate (resolved to the
# ClusterIP by cm_curl and by --cmTlsServerName in ns-3).
cm_base() { # cluster IP
    if [[ -n $CM_PKI ]]; then echo "https://$CM_SVC_NAME:8445"; else echo "http://$1:8080"; fi
}
cm_curl() { # curl arguments; the URL comes from cm_base, $cm_ip_addr is the ClusterIP
    if [[ -n $CM_PKI ]]; then
        curl --cert "$CM_PKI/xapps/Campaign/Campaign.crt" --key "$CM_PKI/xapps/Campaign/Campaign.key" \
            --cacert "$CM_PKI/ca.crt" --tlsv1.3 --connect-to "$CM_SVC_NAME:8445:$cm_ip_addr:8445" "$@"
    else
        curl "$@"
    fi
}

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
            return 0   # the caller checks what the cells received and runs again
        fi
    done
}

stop_ns3() {
    [[ -n "$NS3_PID" ]] || return 0
    kill "$NS3_PID" 2>/dev/null || true
    pkill -f "$NS3_PROC_RE" 2>/dev/null || true
    NS3_PID=""
}

# Runs of this invocation and where each one writes (used by the campaign state).
planned_runs() { local seed sc; for seed in $SEEDS; do for sc in $SCENARIOS; do echo "$seed $sc"; done; done; }
run_out() { echo "$RESULTS/seed-$1/$2"; }   # seed scenario
run_ns3() { echo "$RESULTS/seed-$1/ns3-$2"; }

# --- Campaign state -----------------------------------------------------------
# A campaign takes hours. After a power loss, a crash of the VM or Ctrl-C the next
# start finds what was done and asks whether to continue where it stopped or to
# start from zero (--resume / --restart answer without asking):
#   $RESULTS/campaign.json   parameters of the campaign and the run in progress
#   <run directory>/run.json written last (after sync): the run finished and is valid
# A run without run.json was interrupted: it is deleted and run again from its start.
STATE="$RESULTS/campaign.json"
LOCK=/tmp/nori-run-experiment.lock   # shared with the other O-RAN_*_NORI project (same RIC)

state_get() { # key -> its value in campaign.json (empty when missing or null)
    python3 -c 'import json, sys
try: v = json.load(open(sys.argv[1])).get(sys.argv[2])
except (OSError, ValueError): v = None
print("" if v is None else v)' "$STATE" "$1"
}
state_set() { # key=<JSON value> ...: updates campaign.json atomically (fsync + rename)
    python3 - "$STATE" "$@" <<'PY'
import json, os, sys, time
path = sys.argv[1]
try: st = json.load(open(path))
except (OSError, ValueError): st = {}
for kv in sys.argv[2:]:
    k, v = kv.split("=", 1)
    st[k] = json.loads(v)
st["updated"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
with open(path + ".tmp", "w") as f:
    json.dump(st, f, indent=1); f.write("\n"); f.flush(); os.fsync(f.fileno())
os.replace(path + ".tmp", path)
PY
}
json_str() { python3 -c 'import json, sys; print(json.dumps(" ".join(sys.argv[1:])))' "$@"; }

cm_loss() { # ns3.log -> "sent lost" of the ns-3 requests to the CM (empty when ns-3 did not finish)
    [[ -f "$1" ]] || return 0
    sed -n 's|.*Requests to the CM sent/lost: *\([0-9][0-9]*\) */ *\([0-9][0-9]*\).*|\1 \2|p' "$1" | tail -n 1
}
cm_loss_ok() { # ns3.log: true when ns-3 lost at most MAX_CM_LOSS % of its requests to the CM
    local sl s l
    sl=$(cm_loss "$1")
    [[ -n "$sl" ]] || return 0
    s=${sl% *}; l=${sl#* }
    (( l * 100 <= (s + l) * MAX_CM_LOSS ))
}
# The submgr can accept a subscription (and list it) and fail to send it to the
# e2term: no RIC Indication reaches the xApps and the run has no decisions. What
# the cells received is in ns3.log: one request per cell and xApp, exactly, in
# every sound run (more = repeated after a timeout, less = lost).
N_CELLS=19
ns3_subs() { { grep -ao "Received RIC-SUBSCRIPTION-REQUEST" "$1" 2>/dev/null || true; } | wc -l; } # ns3.log
run_subs_ok() { # seed scenario
    local n
    n=$(python3 -c 'import json, sys; print(len(json.load(open(sys.argv[1]))["xapps"]))' "$(run_out "$1" "$2")/run.json" 2>/dev/null) || return 1
    [[ $(ns3_subs "$(run_ns3 "$1" "$2")/ns3.log") -eq $((n * N_CELLS)) ]]
}
run_valid() { # seed scenario: run.json complete, same parameters, few requests to the CM lost, all subscriptions delivered
    python3 -c 'import json, sys
r = json.load(open(sys.argv[1]))
sys.exit(0 if [r.get("seed"), r.get("simTime"), r.get("warmupTime"), r.get("ran", "nori-cmf")]
         == [int(a) for a in sys.argv[2:5]] + [sys.argv[5]] else 1)' \
        "$(run_out "$1" "$2")/run.json" "$1" "$SIM_TIME" "$WARMUP" "$RAN_PROFILE" 2>/dev/null &&
        cm_loss_ok "$(run_ns3 "$1" "$2")/ns3.log" && run_subs_ok "$1" "$2"
}
prev_params() { # "simTime warmupTime" of the earlier campaign (campaign.json, else a run.json)
    local f
    if [[ -f "$STATE" ]]; then echo "$(state_get simTime) $(state_get warmupTime)"; return; fi
    f=$(find "$RESULTS" -name run.json -print -quit 2>/dev/null)
    [[ -n "$f" ]] || return 0
    python3 -c 'import json, sys; r = json.load(open(sys.argv[1])); print(r["simTime"], r["warmupTime"])' "$f" 2>/dev/null || true
}

campaign_start() {
    local total=0 done_n=0 resumed=0 seed sc invalid="" sl prev cur choice="$ON_PREVIOUS" ans archive
    # One campaign at a time on this RIC. The lock is released when this shell exits
    # (ns-3 is started without it, so an orphan ns-3 does not keep it).
    exec 9>"$LOCK"
    flock -n 9 || fatal "another run_experiment.sh (of this or of the other O-RAN_*_NORI project) is running"
    if pgrep -f "$NS3_PROC_RE" >/dev/null; then
        log "Stopping an ns-3 left running by an interrupted campaign"
        pkill -f "$NS3_PROC_RE" || true
        sleep 2
    fi

    if [[ -n $(state_get current) || -n $(find "$RESULTS" \( -name run.json -o -name ns3.log \) -print -quit 2>/dev/null) ]]; then
        while read -r seed sc; do
            total=$((total + 1))
            [[ -f "$(run_out "$seed" "$sc")/run.json" ]] || continue
            if run_valid "$seed" "$sc"; then
                done_n=$((done_n + 1))
            else
                sl=$(cm_loss "$(run_ns3 "$seed" "$sc")/ns3.log")
                invalid+=$'\n'"    seed $seed, $sc${sl:+ (CM requests lost: ${sl#* } of $(( ${sl% *} + ${sl#* } )))}"
            fi
        done < <(planned_runs)
        prev=$(prev_params)
        cur=$(state_get current)
        echo
        log "Results of an earlier campaign found in $RESULTS"
        [[ -f "$STATE" ]] && log "  started $(state_get started), last update $(state_get updated)"
        [[ -n "$prev" ]] && log "  earlier parameters: sim-time ${prev% *} s, warmup ${prev#* } s"
        log "  $done_n of the $total runs of this invocation are done (sim-time $SIM_TIME s, warmup $WARMUP s)"
        [[ -n "$cur" ]] && log "  interrupted during: $cur (it will run again from its start)"
        [[ -n "$invalid" ]] && log "  not valid, they will run again:$invalid"
        local mismatch=0 prev_sec prev_ran
        [[ -z "$prev" || "$prev" == "$SIM_TIME $WARMUP" ]] || mismatch=1
        prev_sec=$(state_get security)
        if [[ "${prev_sec:-off}" != "$SECURITY_PROFILE" ]]; then
            log "  security settings changed: earlier '${prev_sec:-off}', now '$SECURITY_PROFILE'"
            mismatch=1
        fi
        prev_ran=$(state_get ran)
        if [[ -f "$STATE" && "${prev_ran:-nori-cmf}" != "$RAN_PROFILE" ]]; then
            log "  RAN changed: earlier '${prev_ran:-nori-cmf}', now '$RAN_PROFILE'"
            mismatch=1
        fi
        [[ $mismatch -eq 0 ]] || log "  the parameters changed: continuing is not possible, only starting from zero"

        if [[ -z "$choice" ]]; then
            if [[ -t 0 ]]; then
                while [[ -z "$choice" ]]; do
                    if [[ $mismatch -eq 0 ]]; then
                        read -r -p "Continue where it stopped [c], start from zero [z] (archives these results) or quit [q]? " ans || ans=q
                    else
                        read -r -p "Start from zero [z] (archives these results) or quit [q]? " ans || ans=q
                    fi
                    case "${ans,,}" in
                        c|continue) [[ $mismatch -eq 0 ]] && choice=resume ;;
                        z|zero|r|restart) choice=restart ;;
                        q|quit) log "Nothing done"; exit 0 ;;
                    esac
                done
            else
                choice=resume
                log "No terminal to ask: continuing (--restart starts from zero)"
            fi
        fi
        if [[ $choice == resume ]]; then
            [[ $mismatch -eq 0 ]] || fatal "the earlier campaign used other parameters: --restart, or --results-dir <new dir>"
            log "Continuing: finished runs are kept, the others run from their start"
            resumed=1
        else
            archive="${RESULTS%/}-archive-$(date +%Y%m%d-%H%M%S)"
            mv "$RESULTS" "$archive"
            mkdir -p "$RESULTS"
            log "Starting from zero: the earlier results were moved to $archive"
        fi
    fi
    [[ -f "$STATE" ]] || state_set "project=$(json_str "$(basename "$ROOT")")" \
        "started=$(json_str "$(date '+%F %T')")" "simTime=$SIM_TIME" "warmupTime=$WARMUP" \
        "security=$(json_str "$SECURITY_PROFILE")" "ran=$(json_str "$RAN_PROFILE")"
    [[ $resumed -eq 0 ]] || state_set "resumed=$(json_str "$(date '+%F %T')")"
    state_set "seeds=$(json_str $(planned_runs | awk '!s[$1]++ {print $1}'))" "scenarios=$(json_str $SCENARIOS)" \
        "runs=$(planned_runs | wc -l)" "current=null" "completed=null"
}
run_started() { state_set "current=$(json_str "seed $1, $2 (started $(date '+%F %T'))")"; }
run_finished() { state_set "current=null"; }
campaign_completed() { state_set "current=null" "completed=$(json_str "$(date '+%F %T')")"; }
# ------------------------------------------------------------------------------

# --- Cluster health and automatic recovery -------------------------------------
# On this VM the host sometimes freezes the whole VM for minutes (kernel "soft
# lockup", all CPUs at once). Afterwards Kubernetes 1.16 leaves the cluster broken
# in known ways, which this section detects and repairs:
#   - the node went NotReady and its pods stay Ready=False although their
#     containers run (status not refreshed): kube-dns has no endpoints, no cluster
#     name resolves ("lookup service-ricplt-dbaas-tcp.ricplt: i/o timeout");
#   - CoreDNS does not answer;
#   - the submgr REST API hangs.
# Repair: restart the kubelet when sudo allows it without a password (one line in
# sudoers, see README), else recreate the stale pods (the SDL in dbaas is lost:
# the RIC components that keep their state there are restarted with it).
HEAL_TIMEOUT=600   # s to wait for the node and the pods after a repair

node_name() { kubectl get nodes -o jsonpath='{.items[0].metadata.name}' 2>/dev/null; }
node_ready() { [[ $(kubectl get nodes -o jsonpath='{.items[0].status.conditions[?(@.type=="Ready")].status}' 2>/dev/null) == True ]]; }
pod_table() { # namespace name phase ready containersReady ownerKind, for the namespaces of the RIC
    kubectl get pods -A -o jsonpath='{range .items[*]}{.metadata.namespace}{" "}{.metadata.name}{" "}{.status.phase}{" "}{.status.conditions[?(@.type=="Ready")].status}{" "}{.status.conditions[?(@.type=="ContainersReady")].status}{" "}{.metadata.ownerReferences[0].kind}{"\n"}{end}' 2>/dev/null |
        awk '$1 ~ /^(kube-system|ricplt|ricinfra|ricxapp)$/'
}
stale_pods() { # Running pods whose containers are ready but the pod is not: "namespace name owner"
    # DaemonSet and static pods (kube-proxy, flannel, apiserver...) work without
    # Ready and are not recreated: they are not counted.
    local node
    node=$(node_name)
    pod_table | awk -v sfx="-$node" '$3 == "Running" && $4 != "True" && $5 == "True" &&
        $6 != "DaemonSet" && $6 != "Node" && substr($2, length($2) - length(sfx) + 1) != sfx {print $1, $2, $6}'
}
dns_ok() { # kube-dns has ready endpoints and resolves a name of the RIC
    local ip
    ip=$(kubectl get svc -n kube-system kube-dns -o jsonpath='{.spec.clusterIP}' 2>/dev/null)
    [[ -n "$ip" ]] || return 1
    [[ -n $(kubectl get endpoints -n kube-system kube-dns -o jsonpath='{.subsets[*].addresses[*].ip}' 2>/dev/null) ]] || return 1
    dig +time=3 +tries=2 +short "@$ip" kubernetes.default.svc.cluster.local 2>/dev/null | grep '^[0-9]' >/dev/null
}
submgr_ok() { curl -sf -m 10 "http://$(kubectl get pod -n ricplt -l app=ricplt-submgr -o jsonpath='{.items[0].status.podIP}' 2>/dev/null):8088/ric/v1/subscriptions" >/dev/null; }

cluster_problems() { # one line per problem found (nothing: healthy)
    local n
    node_ready || echo "node not Ready"
    n=$(stale_pods | wc -l)
    [[ $n -eq 0 ]] || echo "$n pods Running but not Ready (status not refreshed after the node was NotReady)"
    dns_ok || echo "cluster DNS (kube-dns) not answering"
    submgr_ok || echo "submgr REST API not answering"
}

# Components without which a run cannot work.
CRITICAL_RE='^(coredns-|statefulset-ricplt-dbaas-server-|deployment-ricplt-(e2mgr|e2term-alpha|submgr|rtmgr|appmgr|conflictmgr)-)'
wait_critical_ready() { # until no stale pod and every critical pod Running and Ready (HEAL_TIMEOUT s)
    local end=$(( $(date +%s) + HEAL_TIMEOUT ))
    while [[ $(date +%s) -lt $end ]]; do
        if [[ -z $(stale_pods) ]] &&
           ! pod_table | awk -v re="$CRITICAL_RE" '$2 ~ re && ($3 != "Running" || $4 != "True")' | grep . >/dev/null; then
            return 0
        fi
        sleep 10
    done
    return 1
}

heal_cluster() { # repairs what cluster_problems finds; false when problems remain
    local problems end ns name owner node dbaas=0
    problems=$(cluster_problems)
    [[ -n "$problems" ]] || return 0
    log "Cluster problems found:"; echo "$problems" | sed 's/^/    /'

    if ! node_ready; then
        log "Waiting for the node to be Ready (up to $HEAL_TIMEOUT s)"
        end=$(( $(date +%s) + HEAL_TIMEOUT ))
        until node_ready || [[ $(date +%s) -ge $end ]]; do sleep 10; done
        node_ready || { log "the node is still not Ready"; return 1; }
    fi

    if [[ -n $(stale_pods) ]]; then
        if sudo -n systemctl restart kubelet 2>/dev/null; then
            log "Restarted the kubelet (refreshes the status of the pods without stopping them)"
            sleep 60
        else
            log "sudo needs a password, the kubelet is not restarted: recreating the stale pods" \
                "(see README to allow 'systemctl restart kubelet' without a password)"
        fi
    fi
    if [[ -n $(stale_pods) ]]; then
        node=$(node_name)
        # CoreDNS first: nothing else resolves names without it. DaemonSet and
        # static pods (kube-proxy, flannel, apiserver...) work without Ready and are kept.
        while read -r ns name owner; do
            [[ $owner == DaemonSet || $owner == Node || $name == *"-$node" ]] && continue
            [[ $name == statefulset-ricplt-dbaas-server-* ]] && dbaas=1
            log "Recreating $ns/$name"
            kubectl delete pod -n "$ns" "$name" --wait=false >/dev/null 2>&1 || true
        done < <(stale_pods | awk '$2 ~ /^coredns-/ {print; next} {rest = rest $0 "\n"} END {printf "%s", rest}')
        if [[ $dbaas -eq 1 ]]; then
            # The SDL is empty again: restart the components that keep state there.
            log "dbaas (SDL) recreated: restarting e2mgr, submgr, rtmgr and appmgr"
            sleep 20
            for c in e2mgr submgr rtmgr appmgr; do
                kubectl delete pod -n ricplt -l app=ricplt-$c --wait=false >/dev/null 2>&1 || true
            done
        fi
    fi
    # A crashing submgr does not recover by itself: repaired below, without this wait.
    if [[ "$problems" != "submgr REST API not answering" ]]; then
        wait_critical_ready || log "some pods are still not Ready after $HEAL_TIMEOUT s"
    fi

    if ! dns_ok; then
        log "Recreating the CoreDNS pods"
        kubectl delete pod -n kube-system -l k8s-app=kube-dns >/dev/null 2>&1 || true
        wait_critical_ready || true
    fi
    if ! submgr_ok; then
        log "The submgr REST API does not answer"
        restart_messaging
    fi

    problems=$(cluster_problems)
    if [[ -n "$problems" ]]; then
        log "Cluster problems remain:"; echo "$problems" | sed 's/^/    /'
        return 1
    fi
    log "Cluster healthy again"
}

# Supervisor: unless --no-auto-recover, the script runs itself as a child. When
# the child stops on an error (exit 1), the supervisor repairs the cluster and
# runs it again with --resume (finished runs are kept). It gives up after
# MAX_RECOVERIES failures in a row without a new finished run. Ctrl-C (130),
# success (0) and usage errors (2) end it.
count_finished() { { find "$RESULTS" -name run.json 2>/dev/null || true; } | wc -l; }
supervise() { # original arguments
    local rc fails=0 before after extra=()
    trap 'exit 130' INT TERM
    while :; do
        before=$(count_finished)
        set +e
        NORI_SUPERVISED=1 "$ROOT/$(basename "$0")" "$@" "${extra[@]}"
        rc=$?
        set -e
        [[ $rc -eq 0 || $rc -eq 2 || $rc -ge 128 ]] && exit $rc
        after=$(count_finished)
        [[ $after -gt $before ]] && fails=0
        fails=$((fails + 1))
        if [[ $fails -gt $MAX_RECOVERIES ]]; then
            log "Giving up: $MAX_RECOVERIES automatic recoveries in a row without a new finished run" \
                "(see the messages above; run the script again to continue)"
            exit $rc
        fi
        echo
        log "==================== automatic recovery $fails of $MAX_RECOVERIES (exit $rc) ===================="
        heal_cluster || log "WARNING: the cluster could not be fully repaired, trying anyway"
        extra=(--resume)
        log "Running again with --resume in 30 s (Ctrl-C stops)"
        sleep 30
    done
}
restart_messaging() { # submgr -> e2term path broken (submgr: "rmrSendToE2T: Send failed") or submgr crashing
    # On start the submgr 0.10.1 deletes the subscriptions it finds in the SDL, and
    # crashes (nil pointer in RMRClient.Allocate) when RMR is not ready yet: with
    # records of finished runs it never starts. They are removed while it is stopped;
    # the xApps subscribe again in every run.
    log "Restarting rtmgr and submgr (subscriptions do not reach the e2term)"
    local dep=deployment/deployment-ricplt-submgr
    kubectl scale -n ricplt $dep --replicas=0 >/dev/null 2>&1 || true
    kubectl wait -n ricplt --for=delete pod -l app=ricplt-submgr --timeout=90s >/dev/null 2>&1 || true
    kubectl exec -n ricplt statefulset-ricplt-dbaas-server-0 -- sh -c \
        "for p in '{submgr_restSubsDb}*' '{submgr_e2SubsDb}*'; do \
             redis-cli --scan --pattern \"\$p\" | xargs -r redis-cli del >/dev/null; done" || true
    kubectl delete pod -n ricplt -l app=ricplt-rtmgr >/dev/null 2>&1 || true
    sleep 5
    kubectl scale -n ricplt $dep --replicas=1 >/dev/null 2>&1 || true
    kubectl rollout status -n ricplt $dep --timeout=180s >/dev/null 2>&1 || log "the submgr is not Ready after 180 s"
    wait_critical_ready || log "some pods are still not Ready after $HEAL_TIMEOUT s"
    sleep 20   # the rtmgr distributes the routes
}
cluster_guard() { # before the campaign and before every run
    local p
    if [[ $AUTO_RECOVER -eq 1 ]]; then
        heal_cluster || die "the cluster is not healthy (see above)"
    else
        p=$(cluster_problems)
        [[ -z "$p" ]] || die "the cluster is not healthy: $(echo "$p" | paste -sd ';')"
    fi
}
# ------------------------------------------------------------------------------

if [[ $AUTO_RECOVER -eq 1 && -z "${NORI_SUPERVISED:-}" ]]; then
    supervise "${ORIG_ARGS[@]}"   # does not return
fi

# ---------------------------------------------------------------------------
log "Checking the environment"
for c in kubectl helm dms_cli docker curl python3 git; do command -v $c >/dev/null || fatal "$c not found"; done
if [[ ! -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]]; then
    git -C "$ROOT" submodule update --init ric-plt-conflictmgr-iacm >/dev/null 2>&1 || true
    [[ -f "$ROOT/ric-plt-conflictmgr-iacm/go.mod" ]] ||
        die "ric-plt-conflictmgr-iacm is empty: copy it or run git submodule update --init (README.md)"
fi
for f in "$ROOT"/*.sh "$ROOT"/*/deploy/deploy.sh; do
    [[ $(tr -dc '\r' < "$f" | head -c 1 | wc -c) -eq 0 ]] ||
        die "$f has CRLF line endings (copied from Windows?): run ./install.sh, it lists the files to convert"
done
[[ -x "$NS3_DIR/ns3" ]] || fatal "ns-3 not found in $NS3_DIR (--ns3-dir)"
[[ -f "$NS3_DIR/contrib/nori/examples/$NS3_PROGRAM.cc" ]] || fatal "$NS3_PROGRAM not installed in $NS3_DIR/contrib/nori (run ./install.sh)"
grep -q "e2StartSpacing" "$NS3_DIR/contrib/nori/examples/nori-cmf.cc" ||
    fatal "$NS3_DIR/contrib/nori/examples/nori-cmf.cc is older than nori-cmf/examples/nori-cmf.cc: run ./install.sh"
kubectl get pods -n ricplt --no-headers | grep e2term-alpha >/dev/null || die "e2term pod not found in ricplt"
for sc in $SCENARIOS; do
    scenario_config "$sc" >/dev/null || fatal "unknown scenario $sc (see --help)"
done
mkdir -p "$RESULTS"
campaign_start
cluster_guard
n_runs=$(( $(echo $SEEDS | wc -w) * $(echo $SCENARIOS | wc -w) ))
log "Seeds: $SEEDS"
log "Scenarios: $SCENARIOS"
log "RAN: $RAN_PROFILE"
if [[ $NS3_PROGRAM == nori-cmf ]]; then
    log "$n_runs runs of ${SIM_TIME} s (first ${WARMUP} s ignored), ~$(( n_runs * (SIM_TIME + 180) / 3600 )) h; results in $RESULTS"
else
    # The full stack runs at ~0.04-0.08x real time (19-38 UEs): ~12-25 s per simulated second.
    log "$n_runs runs of ${SIM_TIME} s simulated (first ${WARMUP} s ignored), ~$(( n_runs * (SIM_TIME * 12 + 180) / 3600 ))-$(( n_runs * (SIM_TIME * 25 + 180) / 3600 )) h at 19-38 UEs; results in $RESULTS"
fi

log "Building $NS3_PROGRAM"
(cd "$NS3_DIR" && ./ns3 build "$NS3_PROGRAM" >/dev/null) || die "ns-3 build failed"
if [[ -n $CM_PKI ]] && [[ $(strings "$(ns3_binary)" | grep -c "https needs OpenSSL") -gt 0 ]]; then
    fatal "--cm-pki: $NS3_PROGRAM built without OpenSSL (install libssl-dev, touch contrib/nori/examples/$NS3_PROGRAM.cc, rebuild)"
fi

if [[ $BUILD -eq 1 ]]; then
    log "Building and pushing the images (conflictmgr, sdl-observer, xappmro, xappmlb, xappml, xappfocused, xappattacker)"
    (cd "$ROOT/ric-plt-conflictmgr-iacm" && docker build . -q -t $REGISTRY/conflictmgr-iacm:1.0.0 --network host >/dev/null &&
        docker push -q $REGISTRY/conflictmgr-iacm:1.0.0 >/dev/null) || die "conflictmgr image"
    (cd "$ROOT/sdl-observer" && docker build . -q -t $REGISTRY/sdl-observer:1.0.0 --network host >/dev/null &&
        docker push -q $REGISTRY/sdl-observer:1.0.0 >/dev/null) || die "sdl-observer image"
    for x in MRO MLB ML Focused Attacker; do
        n=xapp$(echo $x | tr A-Z a-z)
        (cd "$ROOT/xapp-$x" && docker build . -q -t $REGISTRY/$n-iacm:1.0.0 --network host >/dev/null &&
            docker push -q $REGISTRY/$n-iacm:1.0.0 >/dev/null) || die "$n image"
    done
    (cd "$ROOT/ric-plt-conflictmgr-iacm/deploy/e2term-guard" &&
        docker build . -q -t $REGISTRY/iacm-e2term-guard:1.0.0 --network host >/dev/null &&
        docker push -q $REGISTRY/iacm-e2term-guard:1.0.0 >/dev/null) || die "iacm-e2term-guard image"
fi

if [[ $E2TERM_GUARD -eq 1 ]]; then
    log "Closing the direct xApp -> E2 Termination path (iacm-e2term-guard)"
    kubectl apply -f "$GUARD_YAML" >/dev/null || die "iacm-e2term-guard"
    kubectl rollout status -n $PLT_NAMESPACE ds/iacm-e2term-guard --timeout=120s >/dev/null || die "iacm-e2term-guard not ready"
elif kubectl get ds -n $PLT_NAMESPACE iacm-e2term-guard >/dev/null 2>&1; then
    log "Removing the iacm-e2term-guard of an earlier campaign (this one runs without --e2term-guard)"
    kubectl delete -f "$GUARD_YAML" --ignore-not-found >/dev/null || die "removing iacm-e2term-guard"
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
        if run_valid "$seed" "$sc"; then
            log "seed $seed, $sc: already done ($out/run.json), skipped (--force runs it again)"
            return 0
        fi
        log "seed $seed, $sc: the earlier run is not valid, it runs again"
    fi
    cluster_guard
    run_started "$seed" "$sc"
    IFS='|' read -r xapps attacker_env use_observer < <(scenario_config "$sc")
    echo
    log "==================== seed $seed, scenario $sc ===================="
    rm -rf "$out" "$RESULTS/seed-$seed/logs-$sc" "$RESULTS/seed-$seed/ns3-$sc"
    mkdir -p "$out" "$RESULTS/seed-$seed/logs-$sc"
    local logs="$RESULTS/seed-$seed/logs-$sc"

    clear_cmf_tables
    local deploy_args=(--skip-build --mode intent_aware_origin_cmf)
    for f in "${CM_VALUES[@]}"; do deploy_args+=(--values "$f"); done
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
    cm="$(cm_base "$cm_ip_addr")/ric/v1/cmf"
    # The pod is ready a few seconds before kube-proxy routes the ClusterIP to it.
    for _ in $(seq 1 30); do info=$(cm_curl -sf -m 5 "$cm/results") && break; sleep 2; done
    [[ -n "${info:-}" ]] || die "Conflict Manager not reachable at $cm"
    # Sem "| grep -q": com pipefail, o SIGPIPE de quem escreve faria o teste falhar.
    [[ $info == *'"scenario":"intent_aware_origin_cmf"'* ]] || die "Conflict Manager writes $info"
    [[ $(echo "$info" | cm_info_field files) == *verdict_* ]] ||
        die "the Conflict Manager does not write the audit trail (verdict_*.csv): rebuild the image (without --skip-build)"

    log "Reinstalling the scenario xApps: $xapps"
    for x in $ALL_XAPPS; do uninstall_xapp "$x"; done
    deregister_stale_xapps || log "WARNING: appmgr not reachable, stale xApp registrations not checked"
    for x in $xapps; do reinstall_xapp "$x"; done
    # mTLS / E2 Control API: the dms_cli chart does not mount the certificates,
    # so every fresh install is patched again (new pod, new IP: before the SDL
    # Observer learns the IPs below).
    for kv in $CM_TRANSPORT_MAP; do
        [[ " $xapps " == *" ${kv%%=*} "* ]] || continue
        "$ROOT/ric-plt-conflictmgr-iacm/deploy/pki/attach-xapp.sh" "${kv%%=*}" "${kv#*=}" > "$logs/attach-${kv%%=*}.log" 2>&1 ||
            { tail -5 "$logs/attach-${kv%%=*}.log"; die "attach-xapp.sh ${kv%%=*}"; }
        wait_pod_ready "${kv%%=*}"
    done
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
    if [[ $E2TERM_GUARD -eq 1 ]]; then
        # The guard rereads the pod IPs every 5 s: wait until it covers the new xApps.
        local ok=0
        for _ in $(seq 1 12); do
            if "$ROOT/ric-plt-conflictmgr-iacm/conformance/e2term-path-check.sh" $NAMESPACE > "$logs/e2term-path-check.log" 2>&1; then ok=1; break; fi
            sleep 5
        done
        [[ $ok -eq 1 ]] || { cat "$logs/e2term-path-check.log"; die "direct xApp -> e2term path still open"; }
    fi
    e2=$(e2term_ip)
    mkdir -p "$ns3_out"
    local cm_args="--cmUrl=http://$cm_ip_addr:8080"
    if [[ -n $CM_PKI ]]; then
        # mTLS with the NS3 certificate; the URL uses the ClusterIP, the name
        # checked in the CM certificate is the service's.
        cm_args="--cmUrl=https://$cm_ip_addr:8445 --cmTlsServerName=$CM_SVC_NAME --cmTlsCa=$CM_PKI/ca.crt"
        cm_args+=" --cmTlsCert=$CM_PKI/xapps/NS3/NS3.crt --cmTlsKey=$CM_PKI/xapps/NS3/NS3.key"
    fi
    # Options of each program: nori-cmf also runs a built-in MRO/MLB emulation,
    # off here (the real xApps decide); nori-cmf-5gLena has no emulation and
    # prints its simulated time every --progressEvery seconds (sim_now below).
    local ran_args="--emulateXapps=0"
    [[ $NS3_PROGRAM == nori-cmf ]] || ran_args="--progressEvery=10"
    [[ -z $N_UE ]] || ran_args+=" --nUe=$N_UE"
    log "Starting ns-3 $RAN_PROFILE (seed $seed, ${SIM_TIME} s simulated, e2term $e2), log $ns3_out/ns3.log"
    # stdbuf -oL: e2sim prints with printf; written by blocks, the line of the last
    # RIC Subscription Request would stay in memory until the next output, which in
    # nori-cmf-5gLena can take minutes, and the subscription check would miss it.
    (cd "$NS3_DIR" && exec stdbuf -oL ./ns3 run "$NS3_PROGRAM --useE2=1 --ipE2TermRic=$e2 $ran_args \
        $cm_args --simTime=$SIM_TIME --warmupTime=$WARMUP --rngRun=$seed \
        --outputDir=$ns3_out") > "$ns3_out/ns3.log" 2>&1 9>&- &  # 9: campaign lock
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
        RUN_FAILED="only ${n:-0} of 19 cells completed the E2 setup in 120 s (see README, known issues)"
        return 0
    fi
    log "E2 setup: ${n}/19 cells connected; subscribing the xApps one at a time"
    sleep 3
    # shellcheck disable=SC2086
    subscribe_xapps $xapps
    local n_subs=0 want_subs=$(( $(echo $xapps | wc -w) * N_CELLS ))
    for _ in $(seq 1 15); do
        n_subs=$(ns3_subs "$ns3_out/ns3.log")
        [[ $n_subs -lt $want_subs ]] || break
        sleep 2
    done
    if [[ $n_subs -ne $want_subs ]]; then
        stop_ns3
        RUN_FAILED="the cells received $n_subs of $want_subs RIC Subscription Requests"
        restart_messaging
        return 0
    fi
    log "the cells received the $want_subs RIC Subscription Requests"

    # Simulated time reached (simt): nori-cmf keeps up with the clock, so it is
    # the elapsed time; nori-cmf-5gLena runs behind the clock and prints
    # "t=<s> s simulados" every 10 simulated seconds.
    local checked=0 unreachable=0 start elapsed rows dir simt last_simt=-1 last_adv stalled
    start=$(date +%s)
    last_adv=$start
    while kill -0 $NS3_PID 2>/dev/null; do
        sleep 30
        elapsed=$(( $(date +%s) - start ))
        if [[ $NS3_PROGRAM == nori-cmf ]]; then
            simt=$elapsed
        else
            simt=$(sed -n 's/^t=\([0-9]*\).* s simulados.*/\1/p' "$ns3_out/ns3.log" | tail -n 1)
            simt=${simt:-0}
        fi
        if [[ $simt -gt $last_simt ]]; then last_simt=$simt; last_adv=$(date +%s); fi
        stalled=$(( $(date +%s) - last_adv ))
        rows=$(cm_curl -sf "$cm/results" | cm_info_field rows 2>/dev/null || echo "?")
        if [[ $NS3_PROGRAM == nori-cmf ]]; then
            log "seed $seed, $sc: ${elapsed} s elapsed, ${rows} CSV rows written by the CM"
        else
            log "seed $seed, $sc: ${elapsed} s elapsed, t=${simt} of ${SIM_TIME} s simulated, ${rows} CSV rows written by the CM"
        fi
        # Watchdog: after a VM freeze the cluster can lose the CM (service without
        # endpoints) and ns-3 then crawls through request timeouts for hours.
        # nori-cmf must finish in about SIM_TIME of real time; nori-cmf-5gLena is
        # slow by design, so for it the sign is a simulated time that stops
        # advancing (15 min without a new progress line: 10 simulated seconds
        # take at most ~5 min at 38 UEs).
        if [[ $rows == "?" ]]; then unreachable=$((unreachable + 1)); else unreachable=0; fi
        if [[ $unreachable -ge 6 ]] ||
            [[ $NS3_PROGRAM == nori-cmf && $elapsed -gt $((SIM_TIME * 3 / 2 + 300)) ]] ||
            [[ $NS3_PROGRAM != nori-cmf && $stalled -gt 900 ]]; then
            stop_ns3
            die "seed $seed, $sc: run stopped, the CM did not answer for 3 min or ns-3 stopped advancing (${elapsed} s elapsed, t=${simt} of ${SIM_TIME} s simulated; cluster broken after a VM freeze?)"
        fi
        if [[ $checked -eq 0 && $simt -ge $((WARMUP + 30)) ]]; then
            checked=1
            info=$(cm_curl -sf "$cm/results" || echo '{"directory":"","files":[]}')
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
                stop_ns3
                RUN_FAILED="no decision of${missing} has reached the CM after $elapsed s"
                restart_messaging
                return 0
            else
                log "xApp decisions are flowing through the CM:${expected}"
            fi
        fi
    done
    wait $NS3_PID || { NS3_PID=""; die "ns-3 failed, see $ns3_out/ns3.log"; }
    NS3_PID=""
    grep -A2 "Requests to the CM" "$ns3_out/ns3.log" | head -1 || true

    log "Collecting the CSV files of the CM"
    info=$(cm_curl -sf "$cm/results") || die "Conflict Manager not reachable"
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
    cm_curl -sf "$cm/conflicts" > "$logs/conflicts.json" || true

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

    # Without the CM most decisions and RAN reports are lost: the run does not
    # represent the scenario (seen with the VM overloaded: kernel soft lockups,
    # CoreDNS stalled). No run.json: the main loop runs it again.
    local sl
    sl=$(cm_loss "$ns3_out/ns3.log")
    if ! cm_loss_ok "$ns3_out/ns3.log"; then
        RUN_FAILED="ns-3 lost ${sl#* } of $(( ${sl% *} + ${sl#* } )) requests to the CM (more than $MAX_CM_LOSS %; VM overloaded?)"
        return 0
    fi
    n_subs=$(ns3_subs "$ns3_out/ns3.log")
    if [[ $n_subs -ne $want_subs ]]; then
        RUN_FAILED="the cells received $n_subs RIC Subscription Requests instead of $want_subs (repeated during the run)"
        restart_messaging
        return 0
    fi
    sync   # the CSV files and logs reach the disk before run.json marks the run finished

    # run.json marks the run as finished and records what compute_results.py
    # needs as ground truth (who is the attacker, which xApps were present).
    python3 - "$out/run.json" "$seed" "$sc" "$xapps" "$attacker_env" "$SIM_TIME" "$WARMUP" "{$unavailable}" "${sl:-}" "$SECURITY_PROFILE" "$RAN_PROFILE" <<'PY'
import json, os, sys, time
path, seed, sc, xapps, env, sim, warm, unavailable, loss, security, ran = sys.argv[1:]
actors = {"xappmro": "MRO", "xappmlb": "MLB", "xappml": "ML", "xappfocused": "Focused", "xappattacker": "Attacker"}
run = {"seed": int(seed), "scenario": sc, "xapps": xapps.split(),
       "actors": [actors.get(x, x) for x in xapps.split()],
       "attacker": dict(kv.split("=", 1) for kv in env.split()),
       "simTime": int(sim), "warmupTime": int(warm),
       "cmfVerdictUnavailable": json.loads(unavailable),
       "cmRequests": dict(zip(("sent", "lost"), map(int, loss.split()))) if loss else None,
       "security": security,
       "ran": ran,
       "finished": time.strftime("%Y-%m-%dT%H:%M:%S%z")}
with open(path + ".tmp", "w") as f:   # atomic and on disk: a power loss leaves no truncated run.json
    json.dump(run, f, indent=1); f.flush(); os.fsync(f.fileno())
os.replace(path + ".tmp", path)
PY
    run_finished
}

# Not "run_scenario || ...": set -e is off inside a function called from a || list.
# A run that fails without a script error (E2 setup incomplete, CM requests lost)
# sets RUN_FAILED and is run again.
ATTEMPTS=3
for seed in $SEEDS; do
    for sc in $SCENARIOS; do
        for attempt in $(seq 1 $ATTEMPTS); do
            RUN_FAILED=""
            run_scenario "$seed" "$sc"
            [[ -n "$RUN_FAILED" ]] || break
            log "seed $seed, $sc: $RUN_FAILED"
            [[ $attempt -lt $ATTEMPTS ]] ||
                die "seed $seed, $sc: not valid in $ATTEMPTS attempts; run again to continue (finished runs are kept)"
            log "seed $seed, $sc: attempt $((attempt + 1)) of $ATTEMPTS in 30 s"
            sleep 30
        done
    done
done
campaign_completed

echo
log "Computing the results"
python3 "$ROOT/compute_results.py" "$RESULTS" --warmup "$WARMUP"
