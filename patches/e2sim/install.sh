#!/usr/bin/env bash
# Instala o e2sim com o patch 0001-ric-control-ack-aper.patch e religa o ns-3.
#
# O patch faz o e2sim responder ao RIC CONTROL REQUEST como o E2AP pede:
#  - em APER (antes: XER, que o e2term descarta com "Error 2 Decoding");
#  - ecoando o RICrequestID e o RANfunctionID do pedido (antes: zeros);
#  - RIC CONTROL FAILURE (ran-function-id-invalid) se a RAN Function não
#    existir; nenhuma resposta se o pedido trouxer RIC Control Ack Request =
#    noAck; Acknowledge com "ack" ou sem o IE.
#
# ATENÇÃO: /usr/local/lib/libe2sim.a e ~/ns-3-dev são usados também pelo
# O-RAN_CMF_NORI. Depois disto, os dois projetos passam a receber as respostas
# corretas no e2term.
#
# Uso:  patches/e2sim/install.sh            # compila, instala (sudo) e religa o ns-3
#       patches/e2sim/install.sh --revert   # volta ao e2sim original
# Variáveis: E2SIM_SRC (padrão ~/e2sim), NS3_DIR (padrão ~/ns-3-dev).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PATCH=$HERE/0001-ric-control-ack-aper.patch
E2SIM_SRC=${E2SIM_SRC:-$HOME/e2sim}
NS3_DIR=${NS3_DIR:-$HOME/ns-3-dev}
ORIG_DEB=$E2SIM_SRC/e2sim/build/e2sim-dev_1.0.0_amd64.deb
NORI_SO=$NS3_DIR/build/lib/libns3.42-nori-default.so
MARK="Sent %s (requestor %ld, instance %ld, function %ld)"

# grep -c em vez de grep -q: com pipefail, o grep -q sai cedo, o strings
# morre com SIGPIPE e o pipeline seria dado como falho.
has_patch() { [[ $(strings "$NORI_SO" | grep -cF "$MARK") -gt 0 ]]; }

relink_ns3() {
    echo "== Religando o ns-3 (nori-cmf) com o novo libe2sim.a"
    rm -f "$NORI_SO"
    (cd "$NS3_DIR" && ./ns3 build nori-cmf >/dev/null)
}

if [[ ${1:-} == --revert ]]; then
    [[ -f $ORIG_DEB ]] || { echo "pacote original não encontrado: $ORIG_DEB" >&2; exit 1; }
    echo "== Reinstalando o e2sim original ($ORIG_DEB)"
    sudo dpkg -i "$ORIG_DEB"
    relink_ns3
    if has_patch; then
        echo "FALHA: o ns-3 ainda contém o e2sim com patch" >&2; exit 1
    fi
    echo "OK: e2sim original de volta"
    exit 0
fi

[[ -f $PATCH ]] || { echo "patch não encontrado: $PATCH" >&2; exit 1; }
[[ -d $E2SIM_SRC/e2sim ]] || { echo "fonte do e2sim não encontrada: $E2SIM_SRC" >&2; exit 1; }
# O pacote original é a forma de reverter: copiado do build antes de qualquer coisa.
[[ -f $ORIG_DEB ]] || echo "aviso: $ORIG_DEB não existe; --revert não vai funcionar" >&2

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
echo "== Compilando o e2sim com o patch em $WORK (a fonte em $E2SIM_SRC não é alterada)"
cp -a "$E2SIM_SRC" "$WORK/e2sim"
(cd "$WORK/e2sim" && git apply "$PATCH")
mkdir -p "$WORK/e2sim/e2sim/build"
(cd "$WORK/e2sim/e2sim/build" && rm -rf ./* && cmake .. -DDEV_PKG=1 >/dev/null && make -j"$(nproc)" package >/dev/null)
DEB=$(ls "$WORK"/e2sim/e2sim/build/e2sim-dev_*_amd64.deb)

echo "== Instalando $(basename "$DEB") (sudo)"
sudo dpkg -i "$DEB"
relink_ns3

if has_patch; then
    echo "OK: ns-3 religado com o e2sim corrigido"
else
    echo "FALHA: $NORI_SO não contém o e2sim corrigido" >&2
    exit 1
fi
echo "Para voltar ao original: $0 --revert"
