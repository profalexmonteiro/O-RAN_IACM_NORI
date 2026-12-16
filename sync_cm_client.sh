#!/usr/bin/env bash
# Mantém idênticas, em todos os xApps migrados, as cópias do cliente do CM
# (src/cm_client.py e src/ricapi/). A fonte é xapp-MRO: cada xApp gera a
# própria imagem a partir do seu diretório, então o código é copiado, não
# compartilhado.
#   ./sync_cm_client.sh          copia xapp-MRO -> demais xApps
#   ./sync_cm_client.sh --check  só verifica (sai com 1 se alguma cópia divergir)
set -euo pipefail
cd "$(dirname "$0")"
SRC=xapp-MRO/src
TARGETS="xapp-MLB xapp-ML xapp-Focused"
check=0; [[ "${1:-}" == --check ]] && check=1
rc=0
for t in $TARGETS; do
    if [[ $check -eq 1 ]]; then
        diff -q "$SRC/cm_client.py" "$t/src/cm_client.py" >/dev/null 2>&1 &&
            diff -rq -x __pycache__ "$SRC/ricapi" "$t/src/ricapi" >/dev/null 2>&1 ||
            { echo "$t: cópia do cliente do CM diverge de $SRC"; rc=1; }
    else
        cp "$SRC/cm_client.py" "$t/src/cm_client.py"
        rm -rf "$t/src/ricapi"
        cp -r "$SRC/ricapi" "$t/src/ricapi"
        rm -rf "$t/src/ricapi/__pycache__"
        echo "$t: atualizado"
    fi
done
exit $rc
