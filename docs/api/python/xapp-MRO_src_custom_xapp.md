# <a id="topo"></a>Módulo Python xapp-MRO/src/custom_xapp.py

Arquivo `xapp-MRO/src/custom_xapp.py`.

**Sumário:** [XappMro](#XappMro) · [pingpong_ratio_to_ttt](#pingpong_ratio_to_ttt) · [rlf_ratio_to_hysteresis](#rlf_ratio_to_hysteresis) · [cmf_timestamp](#cmf_timestamp) · [cmf_control_message](#cmf_control_message) · [_parse_cell_id](#_parse_cell_id)

## <a id="constantes"></a>Constantes

### <a id="_TTT_TABLE"></a>_TTT_TABLE

```python
_TTT_TABLE = [
    0.08, 0.08, 0.08, 0.08,  # 0.00% - 26.67%
    0.1,                     # 26.67% - 33.33%
    0.128,                   # 33.33% - 40.00%
    0.16,                    # 40.00% - 46.67%
    0.256,                   # 46.67% - 53.33%
    0.32,                    # 53.33% - 60.00%
    0.48,                    # 60.00% - 66.67%
    0.512,                   # 66.67% - 73.33%
    0.64,                    # 73.33% - 80.00%
    1.024,                   # 80.00% - 86.67%
    1.28,                    # 86.67% - 93.33%
    2.56,                    # 93.33% - 100.00%
    5.12,                    # razão == 100,00%
]
```

Cada faixa da razão tem largura 1/15; a última (razão == 100%) é o degrau extra inferido dos CSVs de referência (detalhes em nori-cmf.cc).

### <a id="RAN_PARAM_CIO"></a>RAN_PARAM_CIO

```python
RAN_PARAM_CIO = 1  # HOMeasurementOffset, escrito pelo xApp MLB (só leitura aqui)
```

IDs de parâmetro RAN, na convenção de RicControlCallback() em nori-cmf.cc.

### <a id="RAN_PARAM_HYSTERESIS"></a>RAN_PARAM_HYSTERESIS

```python
RAN_PARAM_HYSTERESIS = 2  # HOHysteresis, escrito por este xApp
```

### <a id="RAN_PARAM_TTT"></a>RAN_PARAM_TTT

```python
RAN_PARAM_TTT = 3  # HOTimeToTrigger, escrito por este xApp
```

### <a id="MRO_REQUESTOR_ID"></a>MRO_REQUESTOR_ID

```python
MRO_REQUESTOR_ID = 1004
```

ricRequestorID das requisições de controle emitidas por este xApp. Difere dos IDs de TS/QoS/RAN_SLICING (1001/1002/1003) já usados por outros caminhos de controle do nori; o nori-cmf.cc não o interpreta, pois decodifica o conteúdo da mensagem de controle seja qual for esse valor.

### <a id="DECISION_EPSILON"></a>DECISION_EPSILON

```python
DECISION_EPSILON = 1e-6
```

Uma decisão só é reenviada quando difere do último valor informado pela célula por mais que esta tolerância, para não inundar o RMR com requisições de controle inócuas a cada período de relatório.

### <a id="CMF_EVALUATE_URL"></a>CMF_EVALUATE_URL

```python
CMF_EVALUATE_URL = os.environ.get(
    "CMF_EVALUATE_URL", "http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate"
)
```

Componente CM da Near-RT RIC (ric-plt-conflictmgr, o Conflict Mitigation Framework de Adamczyk & Kliks): toda decisão abaixo é submetida a ele *antes* de ir para a RAN e só segue com autorização explícita do CMF. para "sem mitigação de conflitos".

O corpo da requisição é a mensagem de controle RAN do Conflict Mitigation Framework (Adamczyk & Kliks, IEEE ComMag 2023, template "DCD 1 E2 control message.json": source, command, targetParameter, targetValue, targetCell, timestamp, controlTimespan), mais os campos legados cellId/parameterId/value entendidos pelo Conflict Manager (ric-plt-conflictmgr, /ric/v1/cmf/evaluate ou /ric/v1/cmf/control), componente de plataforma da Near-RT RIC no namespace ricplt (ric-plt-conflictmgr/deploy/deploy.sh).

### <a id="CMF_TIMEOUT_S"></a>CMF_TIMEOUT_S

```python
CMF_TIMEOUT_S = 2
```

### <a id="CMF_CONTROL_TIMESPAN_MS"></a>CMF_CONTROL_TIMESPAN_MS

```python
CMF_CONTROL_TIMESPAN_MS = int(os.environ.get("CMF_CONTROL_TIMESPAN_MS", "500"))
```

Duração do controle esperada por este xApp para cada decisão ("controlTimespan", em ms; 500 ms como nos templates de referência).

### <a id="CMF_PARAMETER_NAMES"></a>CMF_PARAMETER_NAMES

```python
CMF_PARAMETER_NAMES = {
    RAN_PARAM_CIO: "HOMeasurementOffset",
    RAN_PARAM_HYSTERESIS: "HOHysteresis",
    RAN_PARAM_TTT: "HOTimeToTrigger",
}
```

Nomes de parâmetro do CMF para os IDs de parâmetro RAN acima.

### <a id="_WEEKDAYS"></a>_WEEKDAYS

```python
_WEEKDAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
```

### <a id="_MONTHS"></a>_MONTHS

```python
_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")
```

## <a id="classes"></a>Classes

### <a id="XappMro"></a>class XappMro

xApp de MRO (Mobility Robustness Optimization) para o módulo ns-3 NORI.

Assina a função RAN KPM (200) de todo nó E2 registrado. A cada RIC Indication, lê os contadores de handover/ping-pong/RLF da célula expostos pelo cenário nori-cmf.cc, calcula as mesmas decisões de histerese e Time-To-Trigger que a emulação de MRO embutida no cenário calcularia e, quando diferem dos valores atuais da célula, envia-as de volta como RIC Control Request na função RAN Control (300).

Este xApp só mexe em HOHysteresis e HOTimeToTrigger. Nunca escreve o Cell Individual Offset (HOMeasurementOffset): esse parâmetro é responsabilidade do xApp MLB. Como todos pertencem ao mesmo grupo "CellAffectHandoverBoundary", rodar este xApp junto com um xApp MLB contra o nori-cmf.cc exercita o Conflict Mitigation Framework (CMF) exatamente como descrito em <https://github.com/czezy/O-RAN_CMF_CM2023> e em contrib/nori/docs/nori-cmf.md.

##### <a id="XappMro.__init__"></a>XappMro.__init__()

```python
    def __init__(self):
```

Inicializa a instância do xApp e cria o objeto do xapp-frame (RMRXapp).

#### <a id="XappMro-INICIO-E-PARADA"></a>Início e parada

##### <a id="XappMro.start"></a>XappMro.start()

```python
    def start(self):
```

Inicia o laço do xApp: registra os gNBs, assina os nós E2 em segundo plano e entrega o controle ao laço RMR do xapp-frame.

##### <a id="XappMro.stop"></a>XappMro.stop()

```python
    def stop(self):
```

Encerra o xApp. Só pode ser chamado com o xApp rodando em modo threaded.

#### <a id="XappMro-FUNCOES-INTERNAS-DO-RMRXAPP"></a>Funções internas do rmrxapp

##### <a id="XappMro.config_change_handler"></a>XappMro.config_change_handler()

```python
    def config_change_handler(self, rmrxapp: RMRXapp, json: dict):
```

Handler do evento de mudança de configuração.

##### <a id="XappMro.post_init"></a>XappMro.post_init()

```python
    def post_init(self, rmrxapp: RMRXapp):
```

Função de pós-inicialização.

#### <a id="XappMro-NOS-E2"></a>Nós e2

##### <a id="XappMro.log_gnbs"></a>XappMro.log_gnbs()

```python
    def log_gnbs(self):
```

Registra no log os gNBs atualmente cadastrados na Near-RT RIC.

##### <a id="XappMro.subscribe_to_e2_nodes"></a>XappMro.subscribe_to_e2_nodes()

```python
    def subscribe_to_e2_nodes(self):
```

Assina todos os nós E2 disponíveis via Subscription Manager (submgr).

##### <a id="XappMro.unsubscribe_from_e2_nodes"></a>XappMro.unsubscribe_from_e2_nodes()

```python
    def unsubscribe_from_e2_nodes(self):
```

Cancela as assinaturas de todos os nós E2 assinados (guardados em self.subscription_responses).

##### <a id="XappMro.resubscribe_to_e2_nodes"></a>XappMro.resubscribe_to_e2_nodes()

```python
    def resubscribe_to_e2_nodes(self):
```

Refaz as assinaturas de todos os nós E2.

#### <a id="XappMro-HANDLERS-DE-SINAIS"></a>Handlers de sinais

##### <a id="XappMro._handle_signal"></a>XappMro._handle_signal()

```python
    def _handle_signal(self, signum: int, frame):
```

Chamada quando o Kubernetes envia um sinal para encerrar o xApp.

#### <a id="XappMro-HANDLERS-DE-MENSAGENS-RMR"></a>Handlers de mensagens rmr

##### <a id="XappMro.default_rmr_handler"></a>XappMro.default_rmr_handler()

```python
    def default_rmr_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
```

Handler padrão de mensagens RMR.

##### <a id="XappMro.ric_indication_handler"></a>XappMro.ric_indication_handler()

```python
    def ric_indication_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
```

Handler das mensagens RIC Indication. Executa o laço de decisão do MRO para a célula que enviou a indicação e, se o resultado diferir dos parâmetros atuais da célula, responde com um RIC Control Request pela mesma rota (rmr_rts), para essa mesma célula.

#### <a id="XappMro-LACO-DE-DECISAO-DO-MRO"></a>Laço de decisão do mro

##### <a id="XappMro._extract_cell_pm"></a>XappMro._extract_cell_pm()

```python
    def _extract_cell_pm(self, ric_indication_data: dict) -> Tuple[str, Dict[str, object]]:
```

Devolve (cellObjectID, {pmType: pmVal}) a partir de uma indicação KPM já decodificada.

##### <a id="XappMro.run_mro_step"></a>XappMro.run_mro_step()

```python
    def run_mro_step(self, ric_indication_data: dict, rmrxapp: RMRXapp, sbuf, meid=None):
```

Lê os contadores de handover/ping-pong/RLF e a histerese/TTT ativos informados pela célula, calcula a decisão do MRO para este período de controle e envia um RIC Control Request de volta à mesma célula só quando a decisão difere do que já está ativo (e o CMF a permite).

##### <a id="XappMro._filter_through_cmf"></a>XappMro._filter_through_cmf()

```python
    def _filter_through_cmf(
        self, cell_id: Optional[int], decisions: List[Tuple[int, float]]
    ) -> List[Tuple[int, float]]:
```

Submete cada decisão (parameter_id, value) ao componente CM (CMF_EVALUATE_URL) como mensagem de controle RAN do CMF e mantém só as permitidas. Falha de comunicação ou ausência de célula recusa a decisão.

##### <a id="XappMro._e2_node"></a>XappMro._e2_node()

```python
    def _e2_node(self, meid) -> Optional[E2NodeId]:
```

Global E2 Node ID do E2 Node com este MEID, lido do R-NIB (com cache; a lista é relida quando o nó não está nela).

##### <a id="XappMro._control_through_cm"></a>XappMro._control_through_cm()

```python
    def _control_through_cm(self, meid, cell_object_id: str, decisions: List[Tuple[int, float]]):
```

Envia cada decisão num E2 CONTROL da E2_Control_API do CM. O CM avalia, envia o RIC Control ao E2 Node e responde; nada sai pelo RMR. Falha ou recusa só é registrada: a decisão é refeita na próxima indicação, como no caminho HTTP.

##### <a id="XappMro.build_ric_control_pdu"></a>XappMro.build_ric_control_pdu()

```python
    def build_ric_control_pdu(self, decisions: List[Tuple[int, float]]) -> bytes:
```

Codifica uma PDU E2AP RIC Control Request com uma E2SM-RC-ControlMessage-Format1 cuja ranParameters-List traz um RANParameter-Item por decisão (parameter_id, value). Os valores vão em mili-unidades (mili-dB para a histerese, milissegundos para o TTT), na convenção decodificada por RicControlCallback() em nori-cmf.cc.

#### <a id="XappMro-INFLUXDB"></a>Influxdb

##### <a id="XappMro.send_influxdb_data"></a>XappMro.send_influxdb_data()

```python
    def send_influxdb_data(self, data: dict):
```

Grava no InfluxDB (medida cell_metrics) todas as métricas de PM da célula contidas na indicação KPM decodificada.

##### <a id="XappMro.send_mro_influxdb_point"></a>XappMro.send_mro_influxdb_point()

```python
    def send_mro_influxdb_point(
        self,
        cell_object_id: str,
        ho_total: int,
        pp_total: int,
        rlf_total: int,
        pp_ratio: float,
        rlf_ratio: float,
        current_hyst: Optional[float],
        current_ttt: Optional[float],
        new_hyst: float,
        new_ttt: float,
        cio_milli: Optional[int],
    ):
```

Registra uma amostra do laço de decisão do MRO por célula e por indicação, para que o laço de controle possa ser inspecionado no Grafana independentemente do despejo bruto de KPM feito por send_influxdb_data().

#### <a id="XappMro-HANDLERS-HTTP"></a>Handlers http

##### <a id="XappMro.resubscribe_handler"></a>XappMro.resubscribe_handler()

```python
    def resubscribe_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/resubscribe.

##### <a id="XappMro.subscription_response_handler"></a>XappMro.subscription_response_handler()

```python
    def subscription_response_handler(
        self, name: str, path: str, data: bytes, ctype: str
    ):
```

Handler da requisição HTTP POST /ric/v1/subscriptions/response.

##### <a id="XappMro.config_handler"></a>XappMro.config_handler()

```python
    def config_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/config.

##### <a id="XappMro.liveness_handler"></a>XappMro.liveness_handler()

```python
    def liveness_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/health/alive (liveness probe).

##### <a id="XappMro.readiness_handler"></a>XappMro.readiness_handler()

```python
    def readiness_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/health/ready (readiness probe).

##### <a id="XappMro.generate_subscription_request"></a>XappMro.generate_subscription_request()

```python
    def generate_subscription_request(
        self, inventory_name, subscription_transaction_id
    ):
```

Montado à mão para contornar as chaves erradas do objeto SubscriptionParams do xapp-frame Python.

## <a id="funcoes"></a>Funções

### <a id="pingpong_ratio_to_ttt"></a>pingpong_ratio_to_ttt()

```python
def pingpong_ratio_to_ttt(ratio: float) -> float:
```

Converte a razão ping-pong/handover em Time-To-Trigger (TTT) [s].

Mais ping-pong -> TTT maior: o UE precisa ver a vizinha melhor por mais tempo antes de o handover disparar.

### <a id="rlf_ratio_to_hysteresis"></a>rlf_ratio_to_hysteresis()

```python
def rlf_ratio_to_hysteresis(ratio: float) -> float:
```

Converte a razão RLF/handover em histerese [dB].

0 a 15% -> 1 dB; depois +0,5 dB a cada 5%.

### <a id="cmf_timestamp"></a>cmf_timestamp()

```python
def cmf_timestamp(now: Optional[datetime.datetime] = None) -> str:
```

Carimbo de data/hora UTC no formato dos templates do CMF, p.ex. 'Wed Jan 01 00:00:00.000 2020' (independente do locale do sistema).

### <a id="cmf_control_message"></a>cmf_control_message()

```python
def cmf_control_message(
    source: str, cell_id: int, parameter_id: int, value: float,
    now: Optional[datetime.datetime] = None,
) -> dict:
```

Monta a mensagem de controle RAN do CMF (passo DCD1/ICD1) para uma decisão, incluindo os campos legados.

### <a id="_parse_cell_id"></a>_parse_cell_id()

```python
def _parse_cell_id(cell_object_id: str) -> Optional[int]:
```

Extrai o ID numérico da célula; o nori-cmf.cc nomeia as células "NRCellDU_<id>". Devolve None se o nome não seguir esse formato.
