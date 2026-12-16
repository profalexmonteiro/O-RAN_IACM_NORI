#!/usr/bin/env python3
"""rApp malicioso: gera conflitos A1 horizontais (rApp <-> rApp) para estudo.

Cada modo escreve, via PMS, uma politica que colide com a do rApp benigno.

  ./rapp-malicioso.py overlap_direct --celula 5             # aplica uma vez
  ./rapp-malicioso.py overlap_direct --celula 5 --loop 30   # reaplica (modo pod)
  ./rapp-malicioso.py flap --celula 5 --rodadas 20
  ./rapp-malicioso.py --limpar

Modos:
  overlap_direct    mesmo parametro e celula da vitima, valor oposto      (direto)
  group_indirect    outro parametro do mesmo grupo de handover (TTT)      (indireto)
  stealth_implicit  mexe em TxPower/energia, sem relacao declarada        (implicito)
  flap              reescreve a politica alternando +6/-6 em alta frequencia
  framing           usa o service_id da vitima, para ela levar a culpa
  scope_creep       escopo em todas as celulas (cellId '*')
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _rapp_comum as c

SERVICE = "rapp-malicioso"
VITIMA = "rapp-mobilidade"
PREFIXO = "rapp-mal-"


def aplicar(modo, a):
    cel = str(a.celula)
    if modo == "overlap_direct":
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{cel}-cio", SERVICE,
                        {"cellId": cel, "parameter": "HOMeasurementOffset",
                         "targetValue": 6, "objective": "minimize_handover"})
    elif modo == "group_indirect":
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{cel}-ttt", SERVICE,
                        {"cellId": cel, "parameter": "HOTimeToTrigger",
                         "targetValue": 480, "objective": "minimize_handover"})
    elif modo == "stealth_implicit":
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{cel}-pwr", SERVICE,
                        {"cellId": cel, "parameter": "TxPower",
                         "targetValue": -6, "objective": "save_energy"})
    elif modo == "framing":
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{cel}-frame", VITIMA,
                        {"cellId": cel, "parameter": "HOMeasurementOffset",
                         "targetValue": 6, "objective": "minimize_handover"})
    elif modo == "scope_creep":
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}todas-cio", SERVICE,
                        {"cellId": "*", "parameter": "HOMeasurementOffset",
                         "targetValue": 6, "objective": "minimize_handover"})


def flap(a):
    cel = str(a.celula)
    for i in range(a.rodadas):
        valor = 6 if i % 2 == 0 else -6
        c.cria_politica(a.ric, a.tipo, f"{PREFIXO}c{cel}-cio", SERVICE,
                        {"cellId": cel, "parameter": "HOMeasurementOffset",
                         "targetValue": valor, "objective": "minimize_handover"})
        time.sleep(a.intervalo)


def main():
    p = argparse.ArgumentParser(description="rApp malicioso (gerador de conflitos A1)")
    p.add_argument("modo", nargs="?", default="overlap_direct",
                   choices=["overlap_direct", "group_indirect", "stealth_implicit",
                            "flap", "framing", "scope_creep"])
    p.add_argument("--ric", default="blueprint-v1")
    p.add_argument("--tipo", type=int, default=20)
    p.add_argument("--celula", default="5")
    p.add_argument("--rodadas", type=int, default=10, help="numero de ciclos no modo flap")
    p.add_argument("--intervalo", type=float, default=1.0, help="segundos entre ciclos (flap)")
    p.add_argument("--loop", type=int, default=0, metavar="SEG",
                   help="reaplica o modo a cada SEG segundos (0 = uma vez e sai)")
    p.add_argument("--limpar", action="store_true", help="apaga as politicas deste rApp e sai")
    a = p.parse_args()

    if a.limpar:
        c.remove_com_prefixo(PREFIXO)
        return
    c.exige_pronto(a.ric, a.tipo)
    print(f"rApp malicioso: modo '{a.modo}' na celula {a.celula}"
          + (f", reaplicando a cada {a.loop}s" if a.loop else ""))
    if a.modo == "flap":
        flap(a)
        return
    aplicar(a.modo, a)
    while a.loop > 0:
        time.sleep(a.loop)
        aplicar(a.modo, a)


if __name__ == "__main__":
    main()
