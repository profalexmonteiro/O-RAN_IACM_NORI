#!/usr/bin/env bash
# Gera a documentação de referência do O-RAN_CMF_NORI em docs/api/
# (HTML navegável + Markdown versionável), a partir dos comentários do código.
#
#   1. Pacotes Go do Conflict Manager: ric-plt-conflictmgr/docs/tools/godocgen
#      (go/doc; o mesmo gerador do site próprio do CM), com o Go local se houver
#      um >= 1.19 no PATH, senão dentro da imagem golang:1.19.
#   2. Python (xApps, compute_results.py) e C++ (nori-cmf.cc, nori-cmf-5gLena.cc),
#      mais o índice:
#      docs/generate_docs.py (só biblioteca padrão).
#
# Uso: docs/generate_docs.sh            (de qualquer diretório)
#      GO_IMAGE=golang:1.22 docs/generate_docs.sh
set -euo pipefail

DOCS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$DOCS")"
OUT="$DOCS/api"
GO_IMAGE="${GO_IMAGE:-golang:1.19}"
GODOCGEN=ric-plt-conflictmgr/docs/tools/godocgen
# Páginas Go com o cabeçalho e o CSS do site do O-RAN_CMF_NORI.
SITE=(-site "O-RAN_CMF_NORI · documentação de referência" -css ../style.css -home ../index.html)

# Recomeça do zero para não deixar páginas de pacotes ou módulos removidos.
rm -rf "$OUT"
mkdir -p "$OUT/go"

# go/doc/comment (Markdown e HTML dos comentários) existe a partir do Go 1.19.
go_ok() {
    command -v go >/dev/null || return 1
    local v
    v="$(go env GOVERSION 2>/dev/null | sed 's/^go//')"
    [[ "$(printf '%s\n1.19\n' "$v" | sort -V | head -1)" == "1.19" ]]
}

echo ">> pacotes Go (ric-plt-conflictmgr)"
if go_ok; then
    (cd "$ROOT/$GODOCGEN" && go run . -root "$ROOT/ric-plt-conflictmgr" -out "$OUT/go" "${SITE[@]}")
elif command -v docker >/dev/null; then
    docker run --rm -u "$(id -u):$(id -g)" -e GOCACHE=/tmp/gocache -e GOFLAGS=-mod=mod \
        -v "$ROOT:/src" -w "/src/$GODOCGEN" "$GO_IMAGE" \
        go run . -root /src/ric-plt-conflictmgr -out /src/docs/api/go "${SITE[@]}"
else
    echo "aviso: sem Go >= 1.19 nem Docker; a documentação Go não será gerada" >&2
fi

echo ">> Python, C++ e índice"
python3 "$DOCS/generate_docs.py" --root "$ROOT" --out "$OUT"
echo ">> abra $OUT/index.html"
