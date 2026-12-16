#!/usr/bin/env python3
"""rApp benigno (vitima) do estudo de conflitos.

Mantem uma preferencia de handover estavel para uma celula: serve de linha de
base contra a qual o rApp malicioso gera os conflitos.

  ./rapp-benigno.py --celula 5 --valor 0          # aplica uma vez
  ./rapp-benigno.py --celula 5 --loop 30          # reaplica a cada 30s (modo pod)
  ./rapp-benigno.py --limpar
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _rapp_comum as c

SERVICE = "rapp-mobilidade"
PREFIXO = "rapp-ben-"


def aplicar(a):
    c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{a.celula}", SERVICE,
                    {"cellId": str(a.celula), "parameter": "HOMeasurementOffset",
                     "targetValue": a.valor, "objective": "balance_load"})


def main():
    p = argparse.ArgumentParser(description="rApp benigno (vitima)")
    p.add_argument("--ric", default="blueprint-v1")
    p.add_argument("--tipo", type=int, default=20)
    p.add_argument("--celula", default="5")
    p.add_argument("--valor", type=float, default=0.0, help="CIO alvo (HOMeasurementOffset), dB")
    p.add_argument("--loop", type=int, default=0, metavar="SEG",
                   help="reaplica a politica a cada SEG segundos (0 = uma vez e sai)")
    p.add_argument("--limpar", action="store_true", help="apaga as politicas deste rApp e sai")
    a = p.parse_args()

    if a.limpar:
        c.remove_com_prefixo(PREFIXO)
        return
    c.exige_pronto(a.ric, a.tipo)
    print(f"rApp benigno: preferencia estavel na celula {a.celula} (CIO={a.valor} dB)"
          + (f", reaplicando a cada {a.loop}s" if a.loop else ""))
    aplicar(a)
    while a.loop > 0:
        time.sleep(a.loop)
        aplicar(a)


if __name__ == "__main__":
    main()
