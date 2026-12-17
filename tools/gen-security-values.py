#!/usr/bin/env python3
"""Gera o values-security.yaml do Conflict Manager (run_experiment.sh --cm-values).

Uso: tools/gen-security-values.py [-o ARQUIVO] [DIR_DA_PKI]
     DIR_DA_PKI  saída do gen-pki.sh (padrão: ric-plt-conflictmgr-iacm/deploy/pki/out)
     -o ARQUIVO  padrão: DIR_DA_PKI/values-security.yaml

A authz vem do authz.yaml do gen-pki.sh. Os 19 nós E2 são calculados, sem
precisar da simulação rodando: o e2sim do ns-3 grava no gNB ID (28 bits) os
bytes ASCII do número da célula, e o e2mgr forma o ranName com a PLMN e o gNB
ID em hexadecimal. Para conferir com a simulação conectada à RIC:
ric-plt-conflictmgr-iacm/deploy/e2nodes.py.

O modo é "permissive"; deploy/pki/values-enforce.yaml, aplicado depois, troca
para "enforce".

Um arquivo que já tem todos os xApp IDs da authz e todos os nós não é
regravado: o run_experiment.sh só continua uma campanha (--resume) se o
conteúdo dos values for o mesmo.
"""
import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
N_CELLS = 19
RAN_NAME = "gnb_131_313_%08x"  # PLMN fixa do e2sim no ns-3

TEMPLATE = """\
# Gerado por tools/gen-security-values.py (fora do git: depende da PKI local).
# ranges vazio: uma faixa mudaria os vereditos em relação às campanhas sem segurança.
conflictmgr:
  apiTLS:
    secretName: conflictmgr-api-tls
    oauthKey: true
  controls:
    cmf:
      security:
        mode: "permissive"
        ranges: []
        auditFile: /var/lib/conflictmgr-iacm/security-events.jsonl
        authz:
{authz}
      e2control:
        enabled: true
        awaitAck: true
        ranFunctions: [300]
        nodes:
{nodes}
"""


def gnb_id(cell):
    """gNB ID de 28 bits: os bytes ASCII do número, alinhados à esquerda."""
    return int.from_bytes(str(cell).encode("ascii").ljust(4, b"\0"), "big") >> 4


def node(cell):
    gid = gnb_id(cell)
    return f'{{gnbId: "{gid}", cell: "{cell}", ranName: {RAN_NAME % gid}}}'


def indent(lines):
    return "\n".join(" " * 8 + line for line in lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("pki", nargs="?", default=os.path.join(ROOT, "ric-plt-conflictmgr-iacm/deploy/pki/out"))
    parser.add_argument("-o", "--output")
    args = parser.parse_args()
    output = args.output or os.path.join(args.pki, "values-security.yaml")

    try:
        with open(os.path.join(args.pki, "authz.yaml"), encoding="utf-8") as f:
            authz = [line.rstrip("\n") for line in f if line.strip() and not line.startswith("#")]
    except FileNotFoundError as exc:
        sys.exit(f"{exc.filename} não existe: rode ric-plt-conflictmgr-iacm/deploy/pki/gen-pki.sh antes")
    ids = [line.split(":", 1)[1].strip() for line in authz if "xappId:" in line]
    if not ids:
        sys.exit("authz.yaml sem xappId")
    nodes = [node(cell) for cell in range(1, N_CELLS + 1)]

    if os.path.exists(output):
        with open(output, encoding="utf-8") as f:
            current = f.read()
        if all(item in current for item in ids + nodes):
            print(f"{output}: já atualizado, mantido")
            return
        os.replace(output, output + ".bak")
        print(f"{output}: de outra PKI; o anterior ficou em {output}.bak")
    with open(output, "w", encoding="utf-8") as f:
        f.write(TEMPLATE.format(authz=indent(authz), nodes=indent(["- " + n for n in nodes])))
    print(f"{output}: {len(ids)} clientes, {len(nodes)} nós E2")


if __name__ == "__main__":
    main()
