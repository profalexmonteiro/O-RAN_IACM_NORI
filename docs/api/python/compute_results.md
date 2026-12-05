# <a id="topo"></a>Módulo Python compute_results.py

Arquivo `compute_results.py`.

## <a id="visao-geral"></a>Visão geral

Calcula os resultados de avaliação de Adamczyk & Kliks, "Conflict Mitigation Framework and Conflict Detection in O-RAN Near-RT RIC" (IEEE ComMag 2023), seção "Evaluation results" e Fig. 6, a partir dos arquivos CSV gravados pelo Conflict Manager (ric-plt-conflictmgr) ou publicados pelos autores (<https://github.com/czezy/O-RAN_CMF_CM2023>, simulation_results/).

```text
  results/
    no_CM/     avail_*.csv satis_*.csv cb_*.csv rlf_*.csv ho_*.csv pp_*.csv lb_*.csv bs-<id>_*.csv
    prio_MRO/  ...
    prio_MLB/  ...
```

Indicadores acompanhados (os primeiros 150 s dos 1000 s são descartados como aquecimento da simulação):

- carga média das BSs          1 - média(avail)
- satisfação média do usuário  média(satis), sem as amostras sem usuários (nan)
- número de bloqueios de chamada (CB), RLFs, handovers e handovers ping-pong

e, como referência, a razão média de balanceamento de carga (lb, índice de Jain) e os valores médios de cio / hyst / ttt das estações base.

A Fig. 6 mostra, para "prioritize MRO" e "prioritize MLB", a variação de cada indicador em relação à rede sem mitigação de conflitos ("no_CM").

Quando um diretório de cenário contém várias execuções, usa-se o arquivo mais recente de cada tipo (pelo carimbo de data/hora no nome do arquivo).

Uso:

```text
  python3 compute_results.py [dir_resultados] [--warmup 150] [--csv saida.csv]
```

Só a biblioteca padrão do Python é necessária.

**Sumário:** [file_time](#file_time) · [newest_files](#newest_files) · [read_rows](#read_rows) · [after_warmup](#after_warmup) · [mean](#mean) · [indicators](#indicators) · [change](#change) · [fmt](#fmt) · [main](#main)

## <a id="constantes"></a>Constantes

### <a id="SCENARIOS"></a>SCENARIOS

```python
SCENARIOS = [("no_CM", "CMF disabled"), ("prio_MRO", "prioritize MRO"), ("prio_MLB", "prioritize MLB")]
```

Cenários da avaliação: (subdiretório em results/, rótulo na tabela).

### <a id="INDICATORS"></a>INDICATORS

```python
INDICATORS = [
    ("mean_bs_load", "Mean BS load"),
    ("mean_user_satisfaction", "Mean user satisfaction"),
    ("call_blockades", "Number of CBs"),
    ("rlfs", "Number of RLFs"),
    ("handovers", "Number of handovers"),
    ("ping_pong_handovers", "Number of ping-pong handovers"),
]
```

Indicadores da Fig. 6: (chave, rótulo). A variação percentual em relação a no_CM só é calculada para estes.

### <a id="EXTRA"></a>EXTRA

```python
EXTRA = [
    ("mean_lb_ratio", "Mean load-balancing ratio (Jain)"),
    ("mean_cio", "Mean CIO [dB]"),
    ("mean_hyst", "Mean hysteresis [dB]"),
    ("mean_ttt", "Mean TTT [s]"),
]
```

Indicadores complementares, só informativos (sem variação percentual).

### <a id="FILE_RE"></a>FILE_RE

```python
FILE_RE = re.compile(
    r"^(avail|cb|ho|lb|pp|rlf|satis|bs-\d+)_([A-Za-z]{3})_([A-Za-z]{3})_(\d+)_(\d\d)-(\d\d)-(\d\d)_(\d{4})_\d+_[A-Za-z]+\.csv$"
)
```

Nome dos arquivos CSV: <tipo>_<data no formato de time.ctime()>_<n>_<sufixo>.csv, p.ex. avail_Wed_Aug_3_16-34-11_2022_1_prioMRO.csv. O grupo 1 é o tipo do arquivo; os grupos 2 a 8 formam o carimbo de data/hora.

## <a id="funcoes"></a>Funções

### <a id="file_time"></a>file_time()

```python
def file_time(m):
```

Converte o carimbo do nome do arquivo (p.ex. Wed_Aug_3_16-34-11_2022) em segundos desde a época, para comparar execuções.

### <a id="newest_files"></a>newest_files()

```python
def newest_files(directory):
```

Devolve um dicionário tipo -> caminho do arquivo mais recente desse tipo.

Arquivos cujo nome não segue FILE_RE são ignorados.

### <a id="read_rows"></a>read_rows()

```python
def read_rows(path):
```

Lê um CSV e devolve (cabeçalho, linhas de dados).

### <a id="after_warmup"></a>after_warmup()

```python
def after_warmup(rows, warmup):
```

Mantém só as linhas cujo instante (coluna 0, em s) é >= warmup.

### <a id="mean"></a>mean()

```python
def mean(values):
```

Média que ignora NaN; devolve NaN se não sobrar nenhum valor.

### <a id="indicators"></a>indicators()

```python
def indicators(directory, warmup):
```

Calcula todos os indicadores de um diretório de cenário.

Encerra o programa se faltar algum dos arquivos obrigatórios. Eventos (cb, rlf, ho, pp) são contados como linhas; séries (avail, satis, lb, bs-*) são promediadas.

### <a id="change"></a>change()

```python
def change(value, base):
```

Variação percentual de value em relação a base (NaN se indefinida).

### <a id="fmt"></a>fmt()

```python
def fmt(v, key):
```

Formata um valor para a tabela: inteiros como estão, médias com 4 casas.

### <a id="main"></a>main()

```python
def main():
```

Lê os cenários, imprime as tabelas e grava o resumo em CSV.
