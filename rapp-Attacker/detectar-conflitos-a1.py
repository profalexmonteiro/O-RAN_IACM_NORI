#!/usr/bin/env python3
"""Detector simples de conflitos entre politicas A1, para medir o estudo.

Le as politicas do PMS e sinaliza sobreposicoes de escopo. Nao e um mitigador:
serve para tornar visiveis os conflitos que os rApps geram.

  ./detectar-conflitos-a1.py
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _rapp_comum as c

GRUPO_HANDOVER = {"HOMeasurementOffset", "HOHysteresis", "HOTimeToTrigger"}


def main():
    cod, corpo = c._req("GET", "/policies")
    if cod != 200:
        sys.exit(f"ERRO: nao foi possivel listar as politicas (HTTP {cod}).")
    pols = []
    for pid in corpo.get("policy_ids", []):
        _, info = c._req("GET", "/policies/" + pid)
        if isinstance(info, dict):
            d = info.get("policy_data", {})
            pols.append((pid, info.get("service_id", "?"), str(d.get("cellId")),
                         d.get("parameter"), d.get("targetValue"), d.get("objective")))

    print(f"{len(pols)} politica(s) A1 encontradas:")
    for pid, svc, cel, par, val, obj in pols:
        print(f"  - {pid} [{svc}] celula={cel} {par}={val} {obj or ''}")

    achou = False
    # Direto: mesmo escopo (celula) e mesmo parametro, valores diferentes.
    for i in range(len(pols)):
        for j in range(i + 1, len(pols)):
            a, b = pols[i], pols[j]
            if a[2] == b[2] and a[3] == b[3] and a[4] != b[4]:
                print(f"\n[DIRETO] celula {a[2]} {a[3]}: {a[1]}={a[4]} vs {b[1]}={b[4]}")
                achou = True
            elif a[2] == b[2] and a[1] != b[1] and a[3] != b[3] \
                    and a[3] in GRUPO_HANDOVER and b[3] in GRUPO_HANDOVER:
                print(f"\n[INDIRETO] celula {a[2]}, grupo de handover: "
                      f"{a[1]} mexe em {a[3]}, {b[1]} mexe em {b[3]}")
                achou = True
            elif a[2] == b[2] and {a[3], b[3]} & {"TxPower"} and \
                    ({a[3], b[3]} & GRUPO_HANDOVER):
                print(f"\n[IMPLICITO] celula {a[2]}: {a[1]}/{a[3]} e {b[1]}/{b[3]} "
                      f"sem relacao declarada, mas afetam o mesmo KPI")
                achou = True
    if not achou:
        print("\nNenhum conflito de escopo detectado.")


if __name__ == "__main__":
    main()
