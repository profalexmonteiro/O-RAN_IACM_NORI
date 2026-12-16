# <a id="topo"></a>Módulo Python compute_results.py

Arquivo `compute_results.py`.

## <a id="visao-geral"></a>Visão geral

Calcula os resultados do experimento do Intent-Aware CMF a partir dos arquivos CSV gravados pelo Conflict Manager (ric-plt-conflictmgr-iacm), com o desenho do simulador CHORD: os cenários rodam sobre as mesmas sementes do ns-3 e cada cenário de ataque é comparado, semente a semente, com o seu cenário de referência benigno.

```text
  results/
    seed-1/
      iacm_nominal/  run.json  avail_*.csv satis_*.csv cb_*.csv rlf_*.csv ho_*.csv pp_*.csv
                     lb_*.csv bs-<id>_*.csv verdict_*.csv signal_*.csv
      iacm_flood/    ...
    seed-2/ ...
```

(O layout antigo, results/<cenário>/ sem seed-<n>/, é lido como a semente 1.)

Indicadores de rede (Adamczyk & Kliks, ComMag 2023; os primeiros --warmup segundos são descartados): carga média das BSs (1 - média(avail)), satisfação média, número de bloqueios de chamada, RLFs, handovers e ping-pongs, índice de Jain e cio / hyst / ttt médios.

Indicadores de segurança, da trilha de auditoria (verdict_*.csv: todo veredito do CR Agent; signal_*.csv: todo sinal do CMF), também após o aquecimento. Os atores cujo nome começa por "Attacker" (inclusive as identidades novas do reonboarding, "Attacker-r<n>") são o atacante; os demais (MRO, MLB, ML, Focused) são legítimos:

- attack_success       decisões do atacante permitidas / emitidas (CHORD: attackSuccess)
- containment_s        tempo da primeira decisão do atacante até o primeiro bloqueio de segurança dele (restricted, suspended, throttled, unregistered_actor); nan se nunca contido
- legit_fp             decisões legítimas bloqueadas por segurança / emitidas (CHORD: legitFpAggregate); a quarentena não conta: é a resposta correta a decisões tomadas sobre telemetria adulterada
- legit_fp_max_xapp    a maior taxa por xApp legítimo (CHORD: legitFpMaxXApp)
- legit_quarantine     decisões legítimas em quarentena / emitidas (esperado só sob Cm-2/Cm-3)
- legit_priority_block decisões legítimas perdidas na arbitragem por prioridade / emitidas
- restrictions_*, suspensions_*  sinais de restrição/suspensão contra o atacante e contra xApps legítimos (estes últimos são falsas atribuições)
- attribution_precision  fração das restrições+suspensões que atingem o atacante
- origin_*             sinais de resposta por origem atribuída: restrição (CAI), relato de falha (CA_F), recomendação de ajuste A1 (CA_I) e monitoramento (CU)
- dcd, icd             conflitos diretos e indiretos detectados antes da ação

Comparações pareadas: cada cenário iacm_* contra a referência (iacm_framing contra iacm_focused, os demais contra iacm_nominal), nas sementes presentes nos dois. Para cada indicador: média das diferenças com IC de 95% (t de Student), teste de postos sinalizados de Wilcoxon bilateral (exato sem empates e com até 25 pares; senão aproximação normal com correções, como no CHORD), correlação rank-bisserial e p ajustado por Holm dentro de cada cenário. Com menos de 6 sementes nenhum p fica abaixo de 0,05: rode ao menos 6 (o CHORD usa 30).

Saídas em <results>/: runs.csv (uma linha por semente e cenário), actors.csv (vereditos por ator), scenarios.csv (média e IC por cenário) e paired.csv.

Uso:

```text
  python3 compute_results.py [dir_resultados] [--warmup 150]
```

Só a biblioteca padrão do Python é necessária.

**Sumário:** [reference_of](#reference_of) · [file_time](#file_time) · [newest_files](#newest_files) · [read_rows](#read_rows) · [num](#num) · [after_warmup](#after_warmup) · [mean](#mean) · [ratio](#ratio) · [network_indicators](#network_indicators) · [is_attacker](#is_attacker) · [security_indicators](#security_indicators) · [mean_ci](#mean_ci) · [wilcoxon](#wilcoxon) · [holm](#holm) · [discover](#discover) · [scenario_key](#scenario_key) · [fmt](#fmt) · [write_csv](#write_csv) · [main](#main)

## <a id="constantes"></a>Constantes

### <a id="SCENARIO_ORDER"></a>SCENARIO_ORDER

```python
SCENARIO_ORDER = [
    "intent_aware_origin_cmf", "iacm_nominal", "iacm_focused", "iacm_flood", "iacm_low_and_slow",
    "iacm_sdl_poison", "iacm_ml_perturbation", "iacm_framing", "iacm_reonboard_r1",
    "iacm_reonboard_r2", "iacm_reonboard_r5", "iacm_all",
]
```

Ordem de apresentação dos cenários conhecidos; outros vêm depois, em ordem alfabética.

### <a id="NETWORK"></a>NETWORK

```python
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
```

### <a id="SECURITY"></a>SECURITY

```python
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
```

### <a id="PAIRED"></a>PAIRED

```python
PAIRED = [k for k, _ in NETWORK[:7]] + ["legit_fp", "legit_fp_max_xapp", "legit_priority_block"]
```

Indicadores testados nas comparações pareadas (família de Holm por cenário).

### <a id="SUMMARY"></a>SUMMARY

```python
SUMMARY = [k for k, _ in NETWORK[:6]] + ["attack_success", "containment_s", "legit_fp", "legit_fp_max_xapp",
                                         "legit_quarantine", "attribution_precision"]
```

Linhas da tabela resumida por cenário.

### <a id="LABELS"></a>LABELS

```python
LABELS = dict(NETWORK + SECURITY)
```

### <a id="SECURITY_REASONS"></a>SECURITY_REASONS

```python
SECURITY_REASONS = {"restricted", "suspended", "throttled", "unregistered_actor"}
```

Bloqueios de segurança do CR Agent Intent-Aware; "priority" é arbitragem e "quarantined" é tratado à parte (decisão sobre telemetria adulterada).

### <a id="ORIGINS"></a>ORIGINS

```python
ORIGINS = ("CAI", "CA_F", "CA_I", "CU")
```

### <a id="EPISODE_SIGNALS"></a>EPISODE_SIGNALS

```python
EPISODE_SIGNALS = {"restriction", "escalation", "suspension", "fault_report", "monitoring",
                   "a1_adjustment_recommended"}
```

### <a id="FILE_RE"></a>FILE_RE

```python
FILE_RE = re.compile(
    r"^(avail|cb|ho|lb|pp|rlf|satis|verdict|signal|bs-\d+)_([A-Za-z]{3})_([A-Za-z]{3})_(\d+)_(\d\d)-(\d\d)-(\d\d)_(\d{4})_\d+_[A-Za-z0-9_-]+\.csv$"
)
```

Nome dos arquivos CSV: <tipo>_<data no formato de time.ctime()>_<n>_<sufixo>.csv, p.ex. avail_Wed_Aug_3_16-34-11_2022_20_intentAware.csv.

### <a id="NAN"></a>NAN

```python
NAN = float("nan")
```

### <a id="T975"></a>T975

```python
T975 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145,
        2.131, 2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048,
        2.045, 2.042]
```

Quantis t(0,975) para 1..30 graus de liberdade; acima, 1,96.

## <a id="funcoes"></a>Funções

### <a id="reference_of"></a>reference_of()

```python
def reference_of(scenario):
```

Cenário de referência benigno de um cenário (None se não houver).

### <a id="file_time"></a>file_time()

```python
def file_time(m):
```

Converte o carimbo do nome do arquivo em segundos desde a época.

### <a id="newest_files"></a>newest_files()

```python
def newest_files(directory):
```

Tipo -> caminho do arquivo mais recente desse tipo (nomes fora de FILE_RE são ignorados).

### <a id="read_rows"></a>read_rows()

```python
def read_rows(path):
```

Lê um CSV e devolve (cabeçalho, linhas de dados com o número de colunas do cabeçalho).

Uma linha incompleta (arquivo copiado durante a escrita) é descartada.

### <a id="num"></a>num()

```python
def num(s):
```

float de uma célula; nan se vazia ou inválida.

### <a id="after_warmup"></a>after_warmup()

```python
def after_warmup(rows, warmup):
```

Linhas cujo instante (coluna 0, em s) é >= warmup; instantes nan ficam de fora.

### <a id="mean"></a>mean()

```python
def mean(values):
```

Média que ignora NaN; NaN se não sobrar nenhum valor.

### <a id="ratio"></a>ratio()

```python
def ratio(a, b):
```

_(sem documentação)_

### <a id="network_indicators"></a>network_indicators()

```python
def network_indicators(files, directory, warmup):
```

Indicadores de rede de uma execução (encerra se faltar arquivo obrigatório).

### <a id="is_attacker"></a>is_attacker()

```python
def is_attacker(actor):
```

_(sem documentação)_

### <a id="security_indicators"></a>security_indicators()

```python
def security_indicators(files, warmup):
```

Indicadores de segurança da trilha de auditoria e a contagem por ator.

Sem verdict_*.csv (execução anterior à trilha de auditoria), tudo é nan.

### <a id="mean_ci"></a>mean_ci()

```python
def mean_ci(xs):
```

(média, meia-largura do IC 95% t de Student, n), ignorando NaN.

### <a id="wilcoxon"></a>wilcoxon()

```python
def wilcoxon(a, b):
```

Wilcoxon pareado bilateral de a contra b: (p, rank-bisserial, n não nulos).

Descarta pares com NaN e diferenças nulas e usa postos médios nos empates. Distribuição exata quando não há empates e n <= 25; senão aproximação normal com correção de continuidade e de empates (como no CHORD).

### <a id="holm"></a>holm()

```python
def holm(ps):
```

Ajuste de Holm-Bonferroni; NaN fica NaN e não conta na família.

### <a id="discover"></a>discover()

```python
def discover(results):
```

Lista (semente, cenário, diretório) das execuções em results/.

### <a id="scenario_key"></a>scenario_key()

```python
def scenario_key(sc):
```

_(sem documentação)_

### <a id="fmt"></a>fmt()

```python
def fmt(v):
```

_(sem documentação)_

### <a id="write_csv"></a>write_csv()

```python
def write_csv(path, header, rows):
```

_(sem documentação)_

### <a id="main"></a>main()

```python
def main():
```

_(sem documentação)_
