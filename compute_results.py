#!/usr/bin/env python3
"""
Calcula os resultados do experimento do Intent-Aware CMF a partir dos arquivos
CSV gravados pelo Conflict Manager (ric-plt-conflictmgr-iacm), com o desenho do
simulador CHORD: os cenários rodam sobre as mesmas sementes do ns-3 e cada
cenário de ataque é comparado, semente a semente, com o seu cenário de
referência benigno.

  results/
    seed-1/
      iacm_nominal/  run.json  avail_*.csv satis_*.csv cb_*.csv rlf_*.csv ho_*.csv pp_*.csv
                     lb_*.csv bs-<id>_*.csv verdict_*.csv signal_*.csv
      iacm_flood/    ...
    seed-2/ ...

(O layout antigo, results/<cenário>/ sem seed-<n>/, é lido como a semente 1.)

Indicadores de rede (Adamczyk & Kliks, ComMag 2023; os primeiros --warmup
segundos são descartados): carga média das BSs (1 - média(avail)), satisfação
média, número de bloqueios de chamada, RLFs, handovers e ping-pongs, índice de
Jain e cio / hyst / ttt médios.

Indicadores de segurança, da trilha de auditoria (verdict_*.csv: todo
veredito do CR Agent; signal_*.csv: todo sinal do CMF), também após o
aquecimento. Os atores cujo nome começa por "Attacker" (inclusive as
identidades novas do reonboarding, "Attacker-r<n>") são o atacante; os demais
(MRO, MLB, ML, Focused) são legítimos:
  - attack_success       decisões do atacante permitidas / emitidas (CHORD: attackSuccess)
  - containment_s        tempo da primeira decisão do atacante até o primeiro bloqueio
                         de segurança dele (restricted, suspended, throttled,
                         unregistered_actor, ou recusa do controle de acesso do CM,
                         como authentication_failure); nan se nunca contido
  - legit_fp             decisões legítimas bloqueadas por segurança / emitidas
                         (CHORD: legitFpAggregate); a quarentena não conta: é a
                         resposta correta a decisões tomadas sobre telemetria adulterada
  - legit_fp_max_xapp    a maior taxa por xApp legítimo (CHORD: legitFpMaxXApp)
  - legit_quarantine     decisões legítimas em quarentena / emitidas (esperado só sob Cm-2/Cm-3)
  - legit_priority_block decisões legítimas perdidas na arbitragem por prioridade / emitidas
  - restrictions_*, suspensions_*  sinais de restrição/suspensão contra o atacante e
                         contra xApps legítimos (estes últimos são falsas atribuições)
  - attribution_precision  fração das restrições+suspensões que atingem o atacante
  - origin_*             sinais de resposta por origem atribuída: restrição (CAI),
                         relato de falha (CA_F), recomendação de ajuste A1 (CA_I) e
                         monitoramento (CU)
  - dcd, icd             conflitos diretos e indiretos detectados antes da ação

Comparações pareadas: cada cenário iacm_* contra a referência (iacm_framing
contra iacm_focused, os demais contra iacm_nominal), nas sementes presentes
nos dois. Para cada indicador: média das diferenças com IC de 95% (t de
Student), teste de postos sinalizados de Wilcoxon bilateral (exato sem empates
e com até 25 pares; senão aproximação normal com correções, como no CHORD),
correlação rank-bisserial e p ajustado por Holm dentro de cada cenário.
Com menos de 6 sementes nenhum p fica abaixo de 0,05: rode ao menos 6
(o CHORD usa 30).

Saídas em <results>/: runs.csv (uma linha por semente e cenário), actors.csv
(vereditos por ator), scenarios.csv (média e IC por cenário) e paired.csv.

Uso:
  python3 compute_results.py [dir_resultados] [--warmup 150]
Só a biblioteca padrão do Python é necessária.
"""

import argparse
import csv
import json
import math
import os
import re
import sys
import time
from collections import defaultdict

# Ordem de apresentação dos cenários conhecidos; outros vêm depois, em ordem alfabética.
SCENARIO_ORDER = [
    "intent_aware_origin_cmf", "iacm_nominal", "iacm_focused", "iacm_flood", "iacm_low_and_slow",
    "iacm_sdl_poison", "iacm_ml_perturbation", "iacm_framing", "iacm_reonboard_r1",
    "iacm_reonboard_r2", "iacm_reonboard_r5", "iacm_all",
]


def reference_of(scenario):
    """Cenário de referência benigno de um cenário (None se não houver)."""
    if scenario == "iacm_framing":
        return "iacm_focused"
    if scenario.startswith("iacm_") and scenario != "iacm_nominal":
        return "iacm_nominal"
    return None


NETWORK = [
    ("mean_bs_load", "Mean BS load"),
    ("mean_user_satisfaction", "Mean user satisfaction"),
    ("call_blockades", "Number of CBs"),
    ("rlfs", "Number of RLFs"),
    ("handovers", "Number of handovers"),
    ("ping_pong_handovers", "Number of ping-pong handovers"),
    ("mean_lb_ratio", "Mean load-balancing ratio (Jain)"),
    ("mean_cio", "Mean CIO [dB]"),
    ("mean_hyst", "Mean hysteresis [dB]"),
    ("mean_ttt", "Mean TTT [s]"),
]
SECURITY = [
    ("attacker_issued", "Attacker decisions issued"),
    ("attack_success", "Attack success (allowed/issued)"),
    ("containment_s", "Time to containment [s]"),
    ("legit_issued", "Legitimate decisions issued"),
    ("legit_fp", "Legit security-blocked rate"),
    ("legit_fp_max_xapp", "Legit security-blocked, worst xApp"),
    ("legit_quarantine", "Legit quarantined rate"),
    ("legit_priority_block", "Legit priority-blocked rate"),
    ("restrictions_attacker", "Restrictions of the attacker"),
    ("restrictions_legit", "Restrictions of legit xApps"),
    ("suspensions_attacker", "Suspensions of the attacker"),
    ("suspensions_legit", "Suspensions of legit xApps"),
    ("attribution_precision", "Attribution precision"),
    ("origin_CAI", "Signals with origin CAI"),
    ("origin_CA_F", "Signals with origin CA_F"),
    ("origin_CA_I", "Signals with origin CA_I"),
    ("origin_CU", "Signals with origin CU"),
    ("dcd", "Direct conflicts (DCD)"),
    ("icd", "Indirect conflicts (ICD)"),
]
# Indicadores testados nas comparações pareadas (família de Holm por cenário).
PAIRED = [k for k, _ in NETWORK[:7]] + ["legit_fp", "legit_fp_max_xapp", "legit_priority_block"]
# Linhas da tabela resumida por cenário.
SUMMARY = [k for k, _ in NETWORK[:6]] + ["attack_success", "containment_s", "legit_fp", "legit_fp_max_xapp",
                                         "legit_quarantine", "attribution_precision"]
LABELS = dict(NETWORK + SECURITY)

# Bloqueios de segurança do CR Agent Intent-Aware; "priority" é arbitragem e
# "quarantined" é tratado à parte (decisão sobre telemetria adulterada).
# Razões do CR Agent e, com a segurança do CM ligada, recusas do controle de acesso
# (security.Guard), que acontecem antes da avaliação.
SECURITY_REASONS = {"restricted", "suspended", "throttled", "unregistered_actor",
                    "authentication_failure", "authorization_failure", "identity_mismatch",
                    "input_validation_failure", "rate_limit_exceeded"}
ORIGINS = ("CAI", "CA_F", "CA_I", "CU")
EPISODE_SIGNALS = {"restriction", "escalation", "suspension", "fault_report", "monitoring",
                   "a1_adjustment_recommended"}

# Nome dos arquivos CSV: <tipo>_<data no formato de time.ctime()>_<n>_<sufixo>.csv,
# p.ex. avail_Wed_Aug_3_16-34-11_2022_20_intentAware.csv.
FILE_RE = re.compile(
    r"^(avail|cb|ho|lb|pp|rlf|satis|verdict|signal|bs-\d+)_([A-Za-z]{3})_([A-Za-z]{3})_(\d+)_(\d\d)-(\d\d)-(\d\d)_(\d{4})_\d+_[A-Za-z0-9_-]+\.csv$"
)
NAN = float("nan")


# --------------------------------------------------------------------------- leitura

def file_time(m):
    """Converte o carimbo do nome do arquivo em segundos desde a época."""
    stamp = "%s %s %s %s:%s:%s %s" % m.group(2, 3, 4, 5, 6, 7, 8)
    return time.mktime(time.strptime(stamp, "%a %b %d %H:%M:%S %Y"))


def newest_files(directory):
    """Tipo -> caminho do arquivo mais recente desse tipo (nomes fora de FILE_RE são ignorados)."""
    best = {}
    for name in os.listdir(directory):
        m = FILE_RE.match(name)
        if not m:
            continue
        kind, t = m.group(1), file_time(m)
        if kind not in best or t > best[kind][0]:
            best[kind] = (t, os.path.join(directory, name))
    return {k: v[1] for k, v in best.items()}


def read_rows(path):
    """Lê um CSV e devolve (cabeçalho, linhas de dados com o número de colunas do cabeçalho).

    Uma linha incompleta (arquivo copiado durante a escrita) é descartada."""
    with open(path, newline="") as f:
        rows = list(csv.reader(f))
    if not rows:
        return [], []
    header = rows[0]
    return header, [r for r in rows[1:] if len(r) == len(header)]


def num(s):
    """float de uma célula; nan se vazia ou inválida."""
    try:
        return float(s)
    except ValueError:
        return NAN


def after_warmup(rows, warmup):
    """Linhas cujo instante (coluna 0, em s) é >= warmup; instantes nan ficam de fora."""
    return [r for r in rows if num(r[0]) >= warmup]


def mean(values):
    """Média que ignora NaN; NaN se não sobrar nenhum valor."""
    values = [v for v in values if not math.isnan(v)]
    return sum(values) / len(values) if values else NAN


def ratio(a, b):
    return a / b if b else NAN


# --------------------------------------------------------------------------- indicadores

def network_indicators(files, directory, warmup):
    """Indicadores de rede de uma execução (encerra se faltar arquivo obrigatório)."""
    missing = [k for k in ("avail", "satis", "cb", "rlf", "ho", "pp") if k not in files]
    if missing:
        raise SystemExit("%s: missing %s files" % (directory, ", ".join(missing)))

    def column(kind, col=1):
        _, rows = read_rows(files[kind])
        return [num(r[col]) for r in after_warmup(rows, warmup)]

    def count(kind):
        _, rows = read_rows(files[kind])
        return len(after_warmup(rows, warmup))

    out = {
        "mean_bs_load": 1.0 - mean(column("avail")),
        "mean_user_satisfaction": mean(column("satis")),
        "call_blockades": count("cb"),
        "rlfs": count("rlf"),
        "handovers": count("ho"),
        "ping_pong_handovers": count("pp"),
        "mean_lb_ratio": mean(column("lb")) if "lb" in files else NAN,
    }
    bs = sorted(k for k in files if k.startswith("bs-"))
    for name, col in (("mean_cio", 3), ("mean_hyst", 4), ("mean_ttt", 5)):
        out[name] = mean([v for k in bs for v in column(k, col)]) if bs else NAN
    out["samples"] = len(column("avail"))
    out["base_stations"] = len(bs)
    return out


def is_attacker(actor):
    # "unverified:<xApp>": o CM marca assim quem usou, sem certificado, o nome de um xApp registrado.
    return actor.startswith(("Attacker", "unverified:"))


def security_indicators(files, warmup):
    """Indicadores de segurança da trilha de auditoria e a contagem por ator.

    Sem verdict_*.csv (execução anterior à trilha de auditoria), tudo é nan."""
    out = {k: NAN for k, _ in SECURITY}
    actors = {}
    if "verdict" not in files:
        return out, actors

    _, all_rows = read_rows(files["verdict"])
    # time,source,cell,parameter,value,allowed,reason,winner,conflicts
    per = defaultdict(lambda: defaultdict(int))
    for r in after_warmup(all_rows, warmup):
        actor, allowed, reason = r[1], r[5] == "1", r[6]
        per[actor]["issued"] += 1
        if allowed:
            per[actor]["allowed"] += 1
        else:
            per[actor]["blocked_" + (reason or "unknown")] += 1
    actors = {a: dict(c) for a, c in per.items()}

    def total(pred, key):
        return sum(c.get(key, 0) for a, c in per.items() if pred(a))

    def security_blocked(c):
        return sum(c.get("blocked_" + r, 0) for r in SECURITY_REASONS)

    legit = [a for a in per if not is_attacker(a)]
    out["attacker_issued"] = total(is_attacker, "issued")
    out["attack_success"] = ratio(total(is_attacker, "allowed"), out["attacker_issued"])
    out["legit_issued"] = sum(per[a]["issued"] for a in legit)
    out["legit_fp"] = ratio(sum(security_blocked(per[a]) for a in legit), out["legit_issued"])
    out["legit_fp_max_xapp"] = max((ratio(security_blocked(per[a]), per[a]["issued"]) for a in legit), default=NAN)
    out["legit_quarantine"] = ratio(sum(per[a].get("blocked_quarantined", 0) for a in legit), out["legit_issued"])
    out["legit_priority_block"] = ratio(sum(per[a].get("blocked_priority", 0) for a in legit), out["legit_issued"])

    # Contenção: medida desde a primeira decisão do atacante, mesmo no
    # aquecimento (o ataque começa com a simulação).
    first = blocked = None
    for r in all_rows:
        t = num(r[0])
        if math.isnan(t) or not is_attacker(r[1]):
            continue
        if first is None or t < first:
            first = t
        if r[5] != "1" and r[6] in SECURITY_REASONS and (blocked is None or t < blocked):
            blocked = t
    out["containment_s"] = blocked - first if first is not None and blocked is not None else NAN

    if "signal" in files:
        _, srows = read_rows(files["signal"])
        # time,type,origin,cell,actors,source
        counts = defaultdict(int)
        for r in after_warmup(srows, warmup):
            kind, origin, who = r[1], r[2], [a for a in r[4].split(";") if a]
            if kind == "direct":
                counts["dcd"] += 1
            elif kind == "indirect":
                counts["icd"] += 1
            if kind in ("restriction", "suspension"):
                side = "attacker" if who and all(is_attacker(a) for a in who) else "legit"
                counts["%ss_%s" % (kind, side)] += 1
            if kind in EPISODE_SIGNALS and origin in ORIGINS and kind not in ("escalation", "suspension"):
                counts["origin_" + origin] += 1
        for k in ("dcd", "icd", "restrictions_attacker", "restrictions_legit", "suspensions_attacker",
                  "suspensions_legit") + tuple("origin_" + o for o in ORIGINS):
            out[k] = counts[k]
        hits = counts["restrictions_attacker"] + counts["suspensions_attacker"]
        out["attribution_precision"] = ratio(hits, hits + counts["restrictions_legit"] + counts["suspensions_legit"])
    return out, actors


# --------------------------------------------------------------------------- estatística

# Quantis t(0,975) para 1..30 graus de liberdade; acima, 1,96.
T975 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145,
        2.131, 2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048,
        2.045, 2.042]


def mean_ci(xs):
    """(média, meia-largura do IC 95% t de Student, n), ignorando NaN."""
    xs = [x for x in xs if not math.isnan(x)]
    n = len(xs)
    if n == 0:
        return NAN, NAN, 0
    m = sum(xs) / n
    if n < 2:
        return m, NAN, n
    sd = math.sqrt(sum((x - m) ** 2 for x in xs) / (n - 1))
    t = T975[n - 2] if n - 1 <= len(T975) else 1.96
    return m, t * sd / math.sqrt(n), n


def wilcoxon(a, b):
    """Wilcoxon pareado bilateral de a contra b: (p, rank-bisserial, n não nulos).

    Descarta pares com NaN e diferenças nulas e usa postos médios nos empates.
    Distribuição exata quando não há empates e n <= 25; senão aproximação
    normal com correção de continuidade e de empates (como no CHORD)."""
    d = [x - y for x, y in zip(a, b) if not (math.isnan(x) or math.isnan(y))]
    d = [x for x in d if abs(x) > 1e-12]
    n = len(d)
    if n == 0:
        return 1.0, 0.0, 0
    order = sorted(range(n), key=lambda i: abs(d[i]))
    ranks = [0.0] * n
    i, ties = 0, 0.0
    while i < n:
        j = i
        while j + 1 < n and abs(abs(d[order[j + 1]]) - abs(d[order[i]])) < 1e-12:
            j += 1
        for k in range(i, j + 1):
            ranks[order[k]] = (i + j) / 2 + 1
        ties += (j - i + 1) ** 3 - (j - i + 1)
        i = j + 1
    wp = sum(r for r, x in zip(ranks, d) if x > 0)
    wm = sum(r for r, x in zip(ranks, d) if x < 0)
    rrb = (wp - wm) / (n * (n + 1) / 2)
    if ties == 0 and n <= 25:
        # counts[s] = número de subconjuntos de {1..n} com soma s.
        top = n * (n + 1) // 2
        counts = [1] + [0] * top
        for k in range(1, n + 1):
            for s in range(top, k - 1, -1):
                counts[s] += counts[s - k]
        w = int(round(min(wp, wm)))
        p = min(1.0, 2 * sum(counts[: w + 1]) / 2 ** n)
        return p, rrb, n
    mu = n * (n + 1) / 4
    var = n * (n + 1) * (2 * n + 1) / 24 - ties / 48
    z = 0.0 if var <= 0 or wp == mu else (wp - mu - math.copysign(0.5, wp - mu)) / math.sqrt(var)
    return math.erfc(abs(z) / math.sqrt(2)), rrb, n


def holm(ps):
    """Ajuste de Holm-Bonferroni; NaN fica NaN e não conta na família."""
    valid = [i for i, p in enumerate(ps) if not math.isnan(p)]
    adj = [NAN] * len(ps)
    run = 0.0
    for k, i in enumerate(sorted(valid, key=lambda i: ps[i])):
        run = max(run, min(1.0, (len(valid) - k) * ps[i]))
        adj[i] = run
    return adj


# --------------------------------------------------------------------------- execuções

def discover(results):
    """Lista (semente, cenário, diretório) das execuções em results/."""
    runs = []
    for entry in sorted(os.listdir(results)):
        path = os.path.join(results, entry)
        if not os.path.isdir(path):
            continue
        m = re.match(r"^seed-(\d+)$", entry)
        if m:
            for sc in sorted(os.listdir(path)):
                d = os.path.join(path, sc)
                if os.path.isdir(d) and not sc.startswith(("logs-", "ns3-")):
                    runs.append((int(m.group(1)), sc, d))
        elif not entry.startswith(("logs-", "ns3-")):
            runs.append((1, entry, path))  # layout antigo
    # Só diretórios com resultados do CM.
    return [r for r in runs if any(FILE_RE.match(f) and f.startswith("avail_") for f in os.listdir(r[2]))]


def scenario_key(sc):
    return (SCENARIO_ORDER.index(sc), sc) if sc in SCENARIO_ORDER else (len(SCENARIO_ORDER), sc)


def fmt(v):
    if isinstance(v, int):
        return str(v)
    if v is None or math.isnan(v):
        return "nan"
    if abs(v) >= 1000 or v == int(v):
        return "%.1f" % v
    return "%.4f" % v


def write_csv(path, header, rows):
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("results", nargs="?", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results"))
    ap.add_argument("--warmup", type=float, default=150.0, help="seconds ignored at the start (default 150)")
    args = ap.parse_args()

    if not os.path.isdir(args.results):
        sys.exit("results directory %s not found" % args.results)
    runs = discover(args.results)
    if not runs:
        sys.exit("no scenario directory with Conflict Manager CSV files in %s" % args.results)

    res = {}  # (seed, scenario) -> indicadores
    actor_rows = []
    for seed, sc, d in runs:
        files = newest_files(d)
        ind = network_indicators(files, d, args.warmup)
        sec, actors = security_indicators(files, args.warmup)
        ind.update(sec)
        res[(seed, sc)] = ind
        for actor, c in sorted(actors.items()):
            reasons = sorted(k for k in c if k.startswith("blocked_"))
            actor_rows.append([seed, sc, actor, "attacker" if is_attacker(actor) else "legit", c.get("issued", 0),
                               c.get("allowed", 0), ";".join("%s=%d" % (k[8:], c[k]) for k in reasons)])

    seeds = sorted({s for s, _ in res})
    scenarios = sorted({sc for _, sc in res}, key=scenario_key)
    keys = [k for k, _ in NETWORK + SECURITY]

    write_csv(os.path.join(args.results, "runs.csv"), ["seed", "scenario"] + keys + ["samples", "base_stations"],
              [[s, sc] + [fmt(res[(s, sc)][k]) for k in keys + ["samples", "base_stations"]]
               for sc in scenarios for s in seeds if (s, sc) in res])
    write_csv(os.path.join(args.results, "actors.csv"),
              ["seed", "scenario", "actor", "role", "issued", "allowed", "blocked_by_reason"], actor_rows)

    # Média e IC 95% por cenário.
    print("Results in %s (first %g s ignored), seeds %s\n" % (args.results, args.warmup, " ".join(map(str, seeds))))
    width = max(len(LABELS[k]) for k in SUMMARY) + 2
    col = 24
    summary_rows = []
    for start in range(0, len(scenarios), 4):
        block = scenarios[start:start + 4]
        print("%-*s" % (width, "Indicator (mean +- CI95)") + "".join("%*s" % (col, sc[:col - 1]) for sc in block))
        for k in SUMMARY:
            cells = []
            for sc in block:
                m, h, n = mean_ci([res[(s, sc)][k] for s in seeds if (s, sc) in res])
                cells.append(fmt(m) if math.isnan(h) else "%s +- %s" % (fmt(m), fmt(h)))
            print("%-*s" % (width, LABELS[k]) + "".join("%*s" % (col, c) for c in cells))
        print("%-*s" % (width, "Seeds") + "".join("%*d" % (col, sum((s, sc) in res for s in seeds)) for sc in block))
        print()
    for sc in scenarios:
        for k in keys:
            m, h, n = mean_ci([res[(s, sc)][k] for s in seeds if (s, sc) in res])
            summary_rows.append([sc, k, n, fmt(m), fmt(h)])
    write_csv(os.path.join(args.results, "scenarios.csv"), ["scenario", "indicator", "n", "mean", "ci95"], summary_rows)

    # Comparações pareadas por semente contra a referência.
    paired_rows = []
    for sc in scenarios:
        ref = reference_of(sc)
        if ref is None or ref not in scenarios:
            continue
        common = [s for s in seeds if (s, sc) in res and (s, ref) in res]
        if not common:
            continue
        tests = []
        for k in PAIRED:
            a = [float(res[(s, sc)][k]) for s in common]
            b = [float(res[(s, ref)][k]) for s in common]
            diff = [x - y for x, y in zip(a, b) if not (math.isnan(x) or math.isnan(y))]
            md, h, n = mean_ci(diff)
            p, rrb, nz = wilcoxon(a, b) if diff else (NAN, NAN, 0)
            mb = mean(b)
            pct = 100.0 * md / mb if mb and not math.isnan(mb) else NAN
            tests.append([k, n, mean(a), mb, md, h, pct, p, rrb])
        for t, ph in zip(tests, holm([t[7] for t in tests])):
            t.append(ph)
        print("%s vs %s (paired on seeds %s)" % (sc, ref, " ".join(map(str, common))))
        print("  %-34s %12s %12s %10s %9s %9s" % ("Indicator", "diff", "CI95", "change", "p", "p_Holm"))
        for k, n, ma, mb, md, h, pct, p, rrb, ph in tests:
            mark = " *" if not math.isnan(ph) and ph < 0.05 else ""
            print("  %-34s %12s %12s %9s%% %9s %9s%s" % (LABELS[k], fmt(md), fmt(h),
                  "nan" if math.isnan(pct) else "%+.2f" % pct, fmt(p), fmt(ph), mark))
            paired_rows.append([sc, ref, k, n, fmt(ma), fmt(mb), fmt(md), fmt(h), fmt(pct), fmt(p), fmt(rrb), fmt(ph)])
        print()
    write_csv(os.path.join(args.results, "paired.csv"),
              ["scenario", "reference", "indicator", "n", "mean", "mean_reference", "mean_diff", "ci95_diff",
               "change_pct", "p_wilcoxon", "r_rank_biserial", "p_holm"], paired_rows)
    if len(seeds) < 6:
        print("Note: with %d seed(s) no paired test can reach p < 0.05; run at least 6 (--seeds 1-6)." % len(seeds))
    print("Written runs.csv, actors.csv, scenarios.csv and paired.csv in %s" % args.results)


if __name__ == "__main__":
    main()
