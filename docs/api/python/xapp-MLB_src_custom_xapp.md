# <a id="topo"></a>Módulo Python xapp-MLB/src/custom_xapp.py

Arquivo `xapp-MLB/src/custom_xapp.py`.

**Sumário:** [XappMlb](#XappMlb) · [load_to_cio](#load_to_cio) · [cmf_timestamp](#cmf_timestamp) · [cmf_control_message](#cmf_control_message) · [_parse_cell_id](#_parse_cell_id)

## <a id="constantes"></a>Constantes

### <a id="RAN_PARAM_CIO"></a>RAN_PARAM_CIO

```python
RAN_PARAM_CIO = 1  # HOMeasurementOffset, escrito por este xApp
```

IDs de parâmetro RAN, na convenção de RicControlCallback() em nori-cmf.cc.

### <a id="RAN_PARAM_HYSTERESIS"></a>RAN_PARAM_HYSTERESIS

```python
RAN_PARAM_HYSTERESIS = 2  # HOHysteresis, escrito pelo xApp MRO (só leitura aqui)
```

### <a id="RAN_PARAM_TTT"></a>RAN_PARAM_TTT

```python
RAN_PARAM_TTT = 3  # HOTimeToTrigger, escrito pelo xApp MRO (só leitura aqui)
```

### <a id="MLB_REQUESTOR_ID"></a>MLB_REQUESTOR_ID

```python
MLB_REQUESTOR_ID = 1005
```

ricRequestorID das requisições de controle emitidas por este xApp. Difere dos IDs de TS/QoS/RAN_SLICING (1001/1002/1003) e do 1004 do xApp MRO; o nori-cmf.cc não o interpreta, pois decodifica o conteúdo da mensagem de controle seja qual for esse valor.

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

### <a id="XappMlb"></a>class XappMlb

xApp de MLB (Mobility Load Balancing) para o módulo ns-3 NORI.

Assina a função RAN KPM (200) de todo nó E2 registrado. A cada RIC Indication, lê a utilização de PRBs da célula exposta pelo cenário nori-cmf.cc, calcula a mesma decisão de Cell Individual Offset (CIO) que a emulação de MLB embutida no cenário calcularia e, quando ela difere do valor atual da célula, envia-a de volta como RIC Control Request na função RAN Control (300).

Este xApp só mexe em HOMeasurementOffset (CIO). Nunca escreve HOHysteresis nem HOTimeToTrigger: esses parâmetros são responsabilidade do xApp MRO. Como os três pertencem ao mesmo grupo "CellAffectHandoverBoundary", rodar este xApp junto com um xApp MRO contra o nori-cmf.cc exercita o Conflict Mitigation Framework (CMF) exatamente como descrito em <https://github.com/czezy/O-RAN_CMF_CM2023> e em contrib/nori/docs/nori-cmf.md.

##### <a id="XappMlb.__init__"></a>XappMlb.__init__()

```python
    def __init__(self):
```

Inicializa a instância do xApp e cria o objeto do xapp-frame (RMRXapp).

#### <a id="XappMlb-INICIO-E-PARADA"></a>Início e parada

##### <a id="XappMlb.start"></a>XappMlb.start()

```python
    def start(self):
```

Inicia o laço do xApp: registra os gNBs, assina os nós E2 em segundo plano e entrega o controle ao laço RMR do xapp-frame.

##### <a id="XappMlb.stop"></a>XappMlb.stop()

```python
    def stop(self):
```

Encerra o xApp. Só pode ser chamado com o xApp rodando em modo threaded.

#### <a id="XappMlb-FUNCOES-INTERNAS-DO-RMRXAPP"></a>Funções internas do rmrxapp

##### <a id="XappMlb.config_change_handler"></a>XappMlb.config_change_handler()

```python
    def config_change_handler(self, rmrxapp: RMRXapp, json: dict):
```

Handler do evento de mudança de configuração.

##### <a id="XappMlb.post_init"></a>XappMlb.post_init()

```python
    def post_init(self, rmrxapp: RMRXapp):
```

Função de pós-inicialização.

#### <a id="XappMlb-NOS-E2"></a>Nós e2

##### <a id="XappMlb.log_gnbs"></a>XappMlb.log_gnbs()

```python
    def log_gnbs(self):
```

Registra no log os gNBs atualmente cadastrados na Near-RT RIC.

##### <a id="XappMlb.subscribe_to_e2_nodes"></a>XappMlb.subscribe_to_e2_nodes()

```python
    def subscribe_to_e2_nodes(self):
```

Assina todos os nós E2 disponíveis via Subscription Manager (submgr).

##### <a id="XappMlb.unsubscribe_from_e2_nodes"></a>XappMlb.unsubscribe_from_e2_nodes()

```python
    def unsubscribe_from_e2_nodes(self):
```

Cancela as assinaturas de todos os nós E2 assinados (guardados em self.subscription_responses).

##### <a id="XappMlb.resubscribe_to_e2_nodes"></a>XappMlb.resubscribe_to_e2_nodes()

```python
    def resubscribe_to_e2_nodes(self):
```

Refaz as assinaturas de todos os nós E2.

#### <a id="XappMlb-HANDLERS-DE-SINAIS"></a>Handlers de sinais

##### <a id="XappMlb._handle_signal"></a>XappMlb._handle_signal()

```python
    def _handle_signal(self, signum: int, frame):
```

Chamada quando o Kubernetes envia um sinal para encerrar o xApp.

#### <a id="XappMlb-HANDLERS-DE-MENSAGENS-RMR"></a>Handlers de mensagens rmr

##### <a id="XappMlb.default_rmr_handler"></a>XappMlb.default_rmr_handler()

```python
    def default_rmr_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
```

Handler padrão de mensagens RMR.

##### <a id="XappMlb.ric_indication_handler"></a>XappMlb.ric_indication_handler()

```python
    def ric_indication_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
```

Handler das mensagens RIC Indication. Executa o laço de decisão do MLB para a célula que enviou a indicação e, se o resultado diferir do CIO atual da célula, responde com um RIC Control Request pela mesma rota (rmr_rts), para essa mesma célula.

#### <a id="XappMlb-LACO-DE-DECISAO-DO-MLB"></a>Laço de decisão do mlb

##### <a id="XappMlb._extract_cell_pm"></a>XappMlb._extract_cell_pm()

```python
    def _extract_cell_pm(self, ric_indication_data: dict) -> Tuple[str, Dict[str, object]]:
```

Devolve (cellObjectID, {pmType: pmVal}) a partir de uma indicação KPM já decodificada.

##### <a id="XappMlb.run_mlb_step"></a>XappMlb.run_mlb_step()

```python
    def run_mlb_step(self, ric_indication_data: dict, rmrxapp: RMRXapp, sbuf, meid=None):
```

Lê a utilização de PRBs e o CIO ativo informados pela célula, calcula a decisão do MLB para este período de controle e envia um RIC Control Request de volta à mesma célula só quando a decisão difere do que já está ativo (e o CMF a permite).

##### <a id="XappMlb._filter_through_cmf"></a>XappMlb._filter_through_cmf()

```python
    def _filter_through_cmf(
        self, cell_id: Optional[int], decisions: List[Tuple[int, float]]
    ) -> List[Tuple[int, float]]:
```

Submete cada decisão (parameter_id, value) ao componente CM (CMF_EVALUATE_URL) como mensagem de controle RAN do CMF e mantém só as permitidas. Falha de comunicação ou ausência de célula recusa a decisão.

##### <a id="XappMlb._e2_node"></a>XappMlb._e2_node()

```python
    def _e2_node(self, meid) -> Optional[E2NodeId]:
```

Global E2 Node ID do E2 Node com este MEID, lido do R-NIB (com cache; a lista é relida quando o nó não está nela).

##### <a id="XappMlb._control_through_cm"></a>XappMlb._control_through_cm()

```python
    def _control_through_cm(self, meid, cell_object_id: str, decisions: List[Tuple[int, float]]):
```

Envia cada decisão num E2 CONTROL da E2_Control_API do CM. O CM avalia, envia o RIC Control ao E2 Node e responde; nada sai pelo RMR. Falha ou recusa só é registrada: a decisão é refeita na próxima indicação, como no caminho HTTP.

##### <a id="XappMlb.build_ric_control_pdu"></a>XappMlb.build_ric_control_pdu()

```python
    def build_ric_control_pdu(self, decisions: List[Tuple[int, float]]) -> bytes:
```

Codifica uma PDU E2AP RIC Control Request com uma E2SM-RC-ControlMessage-Format1 cuja ranParameters-List traz um RANParameter-Item por decisão (parameter_id, value). Os valores vão em mili-unidades (mili-dB para o CIO), na convenção decodificada por RicControlCallback() em nori-cmf.cc.

#### <a id="XappMlb-INFLUXDB"></a>Influxdb

##### <a id="XappMlb.send_influxdb_data"></a>XappMlb.send_influxdb_data()

```python
    def send_influxdb_data(self, data: dict):
```

Grava no InfluxDB (medida cell_metrics) todas as métricas de PM da célula contidas na indicação KPM decodificada.

##### <a id="XappMlb.send_mlb_influxdb_point"></a>XappMlb.send_mlb_influxdb_point()

```python
    def send_mlb_influxdb_point(
        self,
        cell_object_id: str,
        prb_used: float,
        prb_avail: float,
        load: float,
        current_cio: Optional[float],
        new_cio: float,
        current_hyst: Optional[float],
        current_ttt: Optional[float],
    ):
```

Registra uma amostra do laço de decisão do MLB por célula e por indicação, para que o laço de controle possa ser inspecionado no Grafana independentemente do despejo bruto de KPM feito por send_influxdb_data().

#### <a id="XappMlb-HANDLERS-HTTP"></a>Handlers http

##### <a id="XappMlb.resubscribe_handler"></a>XappMlb.resubscribe_handler()

```python
    def resubscribe_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/resubscribe.

##### <a id="XappMlb.subscription_response_handler"></a>XappMlb.subscription_response_handler()

```python
    def subscription_response_handler(
        self, name: str, path: str, data: bytes, ctype: str
    ):
```

Handler da requisição HTTP POST /ric/v1/subscriptions/response.

##### <a id="XappMlb.config_handler"></a>XappMlb.config_handler()

```python
    def config_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/config.

##### <a id="XappMlb.liveness_handler"></a>XappMlb.liveness_handler()

```python
    def liveness_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/health/alive (liveness probe).

##### <a id="XappMlb.readiness_handler"></a>XappMlb.readiness_handler()

```python
    def readiness_handler(self, name: str, path: str, data: bytes, ctype: str):
```

Handler da requisição HTTP GET /ric/v1/health/ready (readiness probe).

##### <a id="XappMlb.generate_subscription_request"></a>XappMlb.generate_subscription_request()

```python
    def generate_subscription_request(
        self, inventory_name, subscription_transaction_id
    ):
```

Montado à mão para contornar as chaves erradas do objeto SubscriptionParams do xapp-frame Python.

## <a id="funcoes"></a>Funções

### <a id="load_to_cio"></a>load_to_cio()

```python
def load_to_cio(load: float) -> float:
```

Converte a carga da célula (0..1) em Cell Individual Offset (CIO) [dB].

0,00% a 45,45% -> 0 dB; depois +0,5 dB a cada 9,09% (1/11), até 3,5 dB em 100%. Quanto mais carregada a célula, maior o CIO enviado, o que empurra a fronteira de handover e tira usuários dela.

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
