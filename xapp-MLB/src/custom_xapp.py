# Imports das bibliotecas locais (definições ASN.1 geradas com pycrate)
from .asn1_defs.e2sm_kpm_rc import E2SM_KPM_RC
from .asn1_defs.e2ap_2_3 import E2AP_PDU_Descriptions
from .cm_client import (
    CM_TRANSPORT,
    TRANSPORT_E2CONTROL,
    E2ControlClient,
    E2NodeId,
    encode_control_header,
    encode_control_message,
    http_tls_kwargs,
    node_id_from_rnib,
)

# Imports das bibliotecas do O-RAN SC (xapp-frame Python, logger MDC)
from ricxappframe.xapp_frame import RMRXapp, rmr
from mdclogpy import Logger, Level
from ricxappframe import xapp_rest, xapp_subscribe
from ricxappframe.entities.rnib.nb_identity_pb2 import NbIdentity

# Imports de outras bibliotecas
from threading import Thread
import signal
import json
import os
import math
import requests
from typing import Dict, List, Optional, Tuple
import datetime
from influxdb_client import InfluxDBClient, Point, WritePrecision


# ---------------------------------------------------------------------------
# Tabela de decisão do MLB
#
# Reproduz, valor a valor, LoadToCio() do exemplo ns-3 nori-cmf.cc
# (contrib/nori/examples/nori-cmf.cc), que por sua vez reproduz a tabela
# publicada em https://github.com/czezy/O-RAN_CMF_CM2023. Manter as duas
# implementações idênticas bit a bit é o que faz este xApp e a emulação de MLB
# embutida no nori-cmf.cc chegarem à mesma decisão para a mesma carga
# observada, seja qual for o que de fato controla uma dada célula.
# ---------------------------------------------------------------------------


def load_to_cio(load: float) -> float:
    """Converte a carga da célula (0..1) em Cell Individual Offset (CIO) [dB].

    0,00% a 45,45% -> 0 dB; depois +0,5 dB a cada 9,09% (1/11), até 3,5 dB em
    100%. Quanto mais carregada a célula, maior o CIO enviado, o que empurra a
    fronteira de handover e tira usuários dela.
    """
    idx = min(max(int(math.floor(load * 11.0)), 0), 11)
    return 0.5 * max(0, idx - 4)


# IDs de parâmetro RAN, na convenção de RicControlCallback() em nori-cmf.cc.
RAN_PARAM_CIO = 1  # HOMeasurementOffset, escrito por este xApp
RAN_PARAM_HYSTERESIS = 2  # HOHysteresis, escrito pelo xApp MRO (só leitura aqui)
RAN_PARAM_TTT = 3  # HOTimeToTrigger, escrito pelo xApp MRO (só leitura aqui)

# ricRequestorID das requisições de controle emitidas por este xApp. Difere dos
# IDs de TS/QoS/RAN_SLICING (1001/1002/1003) e do 1004 do xApp MRO; o nori-cmf.cc
# não o interpreta, pois decodifica o conteúdo da mensagem de controle seja
# qual for esse valor.
MLB_REQUESTOR_ID = 1005

# Uma decisão só é reenviada quando difere do último valor informado pela
# célula por mais que esta tolerância, para não inundar o RMR com requisições
# de controle inócuas a cada período de relatório.
DECISION_EPSILON = 1e-6

# Componente CM da Near-RT RIC (ric-plt-conflictmgr, o Conflict Mitigation
# Framework de Adamczyk & Kliks): toda decisão abaixo é submetida a ele *antes*
# de ir para a RAN e só segue com autorização explícita do CMF.
# para "sem mitigação de conflitos".
#
# O corpo da requisição é a mensagem de controle RAN do Conflict Mitigation
# Framework (Adamczyk & Kliks, IEEE ComMag 2023, template "DCD 1 E2 control
# message.json": source, command, targetParameter, targetValue, targetCell,
# timestamp, controlTimespan), mais os campos legados cellId/parameterId/value
# entendidos pelo Conflict Manager (ric-plt-conflictmgr, /ric/v1/cmf/evaluate
# ou /ric/v1/cmf/control), componente de plataforma da Near-RT RIC no namespace
# ricplt (ric-plt-conflictmgr/deploy/deploy.sh).
CMF_EVALUATE_URL = os.environ.get(
    "CMF_EVALUATE_URL", "http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate"
)
CMF_TIMEOUT_S = 2
# Duração do controle esperada por este xApp para cada decisão
# ("controlTimespan", em ms; 500 ms como nos templates de referência).
CMF_CONTROL_TIMESPAN_MS = int(os.environ.get("CMF_CONTROL_TIMESPAN_MS", "500"))
# Nomes de parâmetro do CMF para os IDs de parâmetro RAN acima.
CMF_PARAMETER_NAMES = {
    RAN_PARAM_CIO: "HOMeasurementOffset",
    RAN_PARAM_HYSTERESIS: "HOHysteresis",
    RAN_PARAM_TTT: "HOTimeToTrigger",
}
_WEEKDAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")


def cmf_timestamp(now: Optional[datetime.datetime] = None) -> str:
    """Carimbo de data/hora UTC no formato dos templates do CMF, p.ex.
    'Wed Jan 01 00:00:00.000 2020' (independente do locale do sistema)."""
    now = now or datetime.datetime.now(datetime.timezone.utc)
    return (
        f"{_WEEKDAYS[now.weekday()]} {_MONTHS[now.month - 1]} {now.day:02d} "
        f"{now.hour:02d}:{now.minute:02d}:{now.second:02d}.{now.microsecond // 1000:03d} {now.year}"
    )


def cmf_control_message(
    source: str, cell_id: int, parameter_id: int, value: float,
    now: Optional[datetime.datetime] = None,
) -> dict:
    """Monta a mensagem de controle RAN do CMF (passo DCD1/ICD1) para uma
    decisão, incluindo os campos legados."""
    return {
        "source": source,
        "command": "Modify",
        "targetParameter": CMF_PARAMETER_NAMES.get(parameter_id, f"RANParameter-{parameter_id}"),
        "targetValue": str(value),
        "targetCell": str(cell_id),
        "timestamp": cmf_timestamp(now),
        "controlTimespan": str(CMF_CONTROL_TIMESPAN_MS),
        # requisição legada {source, cellId, parameterId, value}
        "cellId": cell_id,
        "parameterId": parameter_id,
        "value": value,
    }


class XappMlb:
    """
    xApp de MLB (Mobility Load Balancing) para o módulo ns-3 NORI.

    Assina a função RAN KPM (200) de todo nó E2 registrado. A cada RIC
    Indication, lê a utilização de PRBs da célula exposta pelo cenário
    nori-cmf.cc, calcula a mesma decisão de Cell Individual Offset (CIO) que a
    emulação de MLB embutida no cenário calcularia e, quando ela difere do valor
    atual da célula, envia-a de volta como RIC Control Request na função RAN
    Control (300).

    Este xApp só mexe em HOMeasurementOffset (CIO). Nunca escreve HOHysteresis
    nem HOTimeToTrigger: esses parâmetros são responsabilidade do xApp MRO.
    Como os três pertencem ao mesmo grupo "CellAffectHandoverBoundary", rodar
    este xApp junto com um xApp MRO contra o nori-cmf.cc exercita o Conflict
    Mitigation Framework (CMF) exatamente como descrito em
    https://github.com/czezy/O-RAN_CMF_CM2023 e em contrib/nori/docs/nori-cmf.md.
    """

    def __init__(self):
        """
        Inicializa a instância do xApp e cria o objeto do xapp-frame (RMRXapp).
        """

        self.save_influx = True  # Se True, grava os dados no InfluxDB

        # Logger do xApp em nível DEBUG (registra tudo)
        self.logger = Logger(
            name="XappMlb", level=Level.DEBUG
        )  # O nome aparece em cada entrada; níveis: DEBUG < INFO < WARNING < ERROR
        self.logger.info("Initializing the MLB xApp.")

        # Variáveis de controle do xApp
        self._shutdown = False  # Interrompe o laço do xApp se True
        self._ready = False  # True quando o xApp está pronto para iniciar
        self.subscription_responses: Dict[int, Dict] = (
            {}
        )  # Respostas de assinatura por inventory name do nó E2
        self.sub_id_to_node: Dict[str, str] = (
            {}
        )  # Mapeia IDs de assinatura para inventory names dos nós E2

        # Cria o objeto do xapp-frame
        # Transporte até o CM (cm_client.py): "http" (avaliação + rmr_rts, o
        # comportamento das campanhas) ou "e2control" (E2_Control_API gRPC: o
        # CM avalia e envia o RIC Control).
        self._e2_nodes: Dict[str, E2NodeId] = {}  # MEID -> Global E2 Node ID (R-NIB)
        self._cm_e2control: Optional[E2ControlClient] = None
        if CM_TRANSPORT == TRANSPORT_E2CONTROL:
            self._cm_e2control = E2ControlClient(source="MLB")
            self.logger.info("Controls go through the CM E2 Control API (gRPC).")
        elif CM_TRANSPORT != "http":
            raise ValueError(f"CM_TRANSPORT={CM_TRANSPORT!r}: use http or e2control")

        self._rmrxapp = RMRXapp(
            default_handler=self.default_rmr_handler,  # Chamado quando não há handler específico para a mensagem RMR
            config_handler=self.config_change_handler,  # Chamado quando o inotify detecta mudança na configuração
            post_init=self.post_init,  # Chamado na inicialização do RMRXapp, logo após a do _BaseXapp
            rmr_port=4560,  # Porta de dados do RMR
            rmr_wait_for_ready=True,  # Bloqueia a inicialização até o RMR estar pronto
            use_fake_sdl=False,  # Usar um SDL falso, em memória
        )

        # Registra os handlers de mensagens RMR (12050 = RIC_INDICATION)
        self._rmrxapp.register_callback(
            handler=self.ric_indication_handler, message_type=12050
        )

        # Encerra o xApp ao receber SIGTERM, SIGQUIT ou SIGINT
        signal.signal(signal.SIGTERM, self._handle_signal)
        signal.signal(signal.SIGQUIT, self._handle_signal)
        signal.signal(signal.SIGINT, self._handle_signal)

        # Servidor HTTP em thread própria, escutando em todas as interfaces na porta 8080
        self.http_server = xapp_rest.ThreadedHTTPServer("0.0.0.0", 8080)
        self.http_server.handler.add_handler(
            self.http_server.handler,
            method="GET",
            name="config",
            uri="/ric/v1/config",
            callback=self.config_handler,
        )
        self.http_server.handler.add_handler(
            self.http_server.handler,
            method="GET",
            name="liveness",
            uri="/ric/v1/health/alive",
            callback=self.liveness_handler,
        )
        self.http_server.handler.add_handler(
            self.http_server.handler,
            method="GET",
            name="readiness",
            uri="/ric/v1/health/ready",
            callback=self.readiness_handler,
        )
        self.http_server.handler.add_handler(
            self.http_server.handler,
            method="POST",
            name="sub_resp",
            uri="/ric/v1/subscriptions/response",
            callback=self.subscription_response_handler,
        )
        self.http_server.handler.add_handler(
            self.http_server.handler,
            method="GET",
            name="resubscribe",
            uri="/ric/v1/resubscribe",
            callback=self.resubscribe_handler,
        )
        self.logger.info("Starting HTTP server.")
        self.http_server.start()

        # xApp pronto para iniciar
        self._ready = True
        self.logger.info("xApp is ready.")

        # Cliente do InfluxDB
        if self.save_influx:
            url = "http://influxdb-influxdb2.influxdb.svc.cluster.local:8086"  # URL da instância do InfluxDB
            token = "admin"  # token do InfluxDB
            org = "openranbr"  # organização no InfluxDB
            self.bucket = "openranbr"  # bucket no InfluxDB
            self.client = InfluxDBClient(url=url, token=token, org=org)
            self.write_api = self.client.write_api()

    # ------------------ INÍCIO E PARADA

    def start(self):
        """
        Inicia o laço do xApp: registra os gNBs, assina os nós E2 em segundo
        plano e entrega o controle ao laço RMR do xapp-frame.
        """

        self.log_gnbs()
        Thread(target=self.subscribe_to_e2_nodes).start()
        self._rmrxapp.run()

    def stop(self):
        """
        Encerra o xApp. Só pode ser chamado com o xApp rodando em modo threaded.
        """
        self._shutdown = True
        self.unsubscribe_from_e2_nodes()
        self.logger.info(
            "Calling framework termination to unregister the xApp from AppMgr."
        )
        self._rmrxapp.stop()
        self.http_server.stop()
        if self._cm_e2control is not None:
            self._cm_e2control.close()

    # ------------------ FUNÇÕES INTERNAS DO RMRXAPP

    def config_change_handler(self, rmrxapp: RMRXapp, json: dict):
        """
        Handler do evento de mudança de configuração.
        """
        self.logger.info("Detected a config change event.")

        rmrxapp._config_data = json
        self.logger.debug("New config data: {}.".format(json))

    def post_init(self, rmrxapp: RMRXapp):
        """
        Função de pós-inicialização.
        """
        self.logger.info("Post initialization called.")

    # ------------------ NÓS E2

    def log_gnbs(self):
        """
        Registra no log os gNBs atualmente cadastrados na Near-RT RIC.
        """

        nbid_list = self._rmrxapp.GetListNodebIds()
        if len(nbid_list) == 0:
            self.logger.info("No gNBs registered.")
            return
        for nbid in nbid_list:
            self.logger.info(
                f"Registered gNB: {nbid.inventory_name}, connection status: {nbid.connection_status}"
            )

    def subscribe_to_e2_nodes(self):
        """
        Assina todos os nós E2 disponíveis via Subscription Manager (submgr).
        """
        e2_nodes = self._rmrxapp.GetListNodebIds()
        sub_trs_id = self._rmrxapp.sdl_get(
            namespace="xappmlb", key="subscription_transaction_id"
        )
        if sub_trs_id is None:
            sub_trs_id = 54321
        for node in e2_nodes:
            self.logger.info(
                f"Subscribing to node {node.inventory_name}"
            )  # O inventory name é usado como ID do nó

            # Envia a requisição de assinatura
            subscription_req = self.generate_subscription_request(
                node.inventory_name, sub_trs_id
            )
            self.logger.debug(f"Subscription request: {subscription_req}")
            # Um timeout limitado impede que um nó E2 lento ou inalcançável
            # trave este laço inteiro (e, com ele, a thread HTTP que atende a
            # liveness probe) por tempo indeterminado.
            try:
                resp = requests.post(
                    "http://service-ricplt-submgr-http.ricplt.svc.cluster.local:8088/ric/v1/subscriptions",
                    json=subscription_req,
                    timeout=10,
                )
            except requests.exceptions.RequestException as exc:
                self.logger.warning(
                    f"Subscribe request to node {node.inventory_name} failed: {exc}"
                )
                continue
            status = resp.status_code
            reason = resp.reason

            # Trata a resposta da assinatura
            if int(resp.status_code / 100) != 2:
                self.logger.error(
                    f"Failed to subscribe to node {node.inventory_name}. Status code: {resp.status_code}, reason: {resp.reason}"
                )
                continue
            data = (
                resp.json()
            )  # {"SubscriptionId": "my_string_id", "SubscriptionInstances": null}
            self.sub_id_to_node[data["SubscriptionId"]] = node.inventory_name
            self.subscription_responses[node.inventory_name] = data
            self.logger.debug(
                f"Subscription response from {node.inventory_name}: status = {status}, reason = {reason}, data = {data}"
            )
            self._rmrxapp.sdl_set(
                namespace="xappmlb",
                key="subscription_transaction_id",
                value=sub_trs_id + 1,
            )  # Atualiza sub_trs_id no SDL

    def unsubscribe_from_e2_nodes(self):
        """
        Cancela as assinaturas de todos os nós E2 assinados (guardados em
        self.subscription_responses).
        """

        for sub_id in list(self.sub_id_to_node.keys()):
            try:
                resp = requests.delete(
                    f"http://service-ricplt-submgr-http.ricplt.svc.cluster.local:8088/ric/v1/subscriptions/{sub_id}",
                    timeout=10,
                )
                self.logger.info(
                    f"Unsubscribe from sub id {sub_id}: status = {resp.status_code}, reason = {resp.reason}"
                )
            except requests.exceptions.RequestException as exc:
                self.logger.warning(f"Unsubscribe from sub id {sub_id} failed: {exc}")

        # Descarta o registro de todas as assinaturas recém-canceladas; caso
        # contrário ele cresce sem limite a cada resubscribe_to_e2_nodes() e uma
        # resposta assíncrona atrasada de um id já esquecido ainda poderia ser
        # casada com uma entrada obsoleta.
        self.sub_id_to_node.clear()
        self.subscription_responses.clear()

    def resubscribe_to_e2_nodes(self):
        """
        Refaz as assinaturas de todos os nós E2.
        """
        self.unsubscribe_from_e2_nodes()
        self.subscribe_to_e2_nodes()

    # ------------------ HANDLERS DE SINAIS

    def _handle_signal(self, signum: int, frame):
        """
        Chamada quando o Kubernetes envia um sinal para encerrar o xApp.
        """
        self.logger.info(
            "Received signal {} to stop the xApp.".format(signal.Signals(signum).name)
        )
        self.stop()  # Rotina de encerramento do xApp

    # ------------------ HANDLERS DE MENSAGENS RMR

    def default_rmr_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
        """
        Handler padrão de mensagens RMR.
        """
        self.logger.info("Received RMR message with summary: {}.".format(summary))
        rmrxapp.rmr_free(sbuf)  # Libera o buffer da mensagem RMR

    def ric_indication_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
        """
        Handler das mensagens RIC Indication. Executa o laço de decisão do MLB
        para a célula que enviou a indicação e, se o resultado diferir do CIO
        atual da célula, responde com um RIC Control Request pela mesma rota
        (rmr_rts), para essa mesma célula.
        """

        msg = summary["payload"]

        # Decodifica a PDU E2AP (APER)
        pdu = E2AP_PDU_Descriptions.E2AP_PDU
        pdu.from_aper(msg)
        decoded_pdu = pdu.get_val()
        e2pdu_data = {
            "ricRequestorID": decoded_pdu[1]["value"][1]["protocolIEs"][0]["value"][1][
                "ricRequestorID"
            ],
            "ricInstanceID": decoded_pdu[1]["value"][1]["protocolIEs"][0]["value"][1][
                "ricInstanceID"
            ],
            "RANfunctionID": decoded_pdu[1]["value"][1]["protocolIEs"][1]["value"][1],
            "RICactionID": decoded_pdu[1]["value"][1]["protocolIEs"][2]["value"][1],
            "RICindicationSN": decoded_pdu[1]["value"][1]["protocolIEs"][3]["value"][1],
            "RICindicationType": decoded_pdu[1]["value"][1]["protocolIEs"][4]["value"][
                1
            ],
            "RICcallProcessID": decoded_pdu[1]["value"][1]["protocolIEs"][7]["value"][
                1
            ],
        }

        # Decodifica cabeçalho e mensagem E2SM-KPM da RIC Indication
        ric_indication_header_msg = decoded_pdu[1]["value"][1]["protocolIEs"][5][
            "value"
        ][1]
        ric_indication_message_msg = decoded_pdu[1]["value"][1]["protocolIEs"][6][
            "value"
        ][1]
        ric_indication_header = E2SM_KPM_RC.E2SM_KPM_IndicationHeader
        ric_indication_message = E2SM_KPM_RC.E2SM_KPM_IndicationMessage
        ric_indication_header.from_aper(ric_indication_header_msg)
        ric_indication_message.from_aper(ric_indication_message_msg)
        decoded_ric_indication_header = ric_indication_header.get_val()
        decoded_ric_indication_message = ric_indication_message.get_val()
        ric_indication_data = {
            "indicationHeader": decoded_ric_indication_header,
            "indicationMessage": decoded_ric_indication_message,
        }

        # Envia os dados ao InfluxDB (melhor esforço: não afeta o laço de controle)
        if self.save_influx:
            try:
                self.send_influxdb_data(ric_indication_data)
            except Exception as exc:  # noqa: BLE001 - telemetria nunca deve quebrar o controle
                self.logger.warning(f"Failed to write to InfluxDB: {exc}")

        # ---------------- laço de decisão do MLB ----------------
        self.run_mlb_step(ric_indication_data, rmrxapp, sbuf, summary.get(rmr.RMR_MS_MEID))

        rmrxapp.rmr_free(sbuf)

    # ------------------ LAÇO DE DECISÃO DO MLB

    def _extract_cell_pm(self, ric_indication_data: dict) -> Tuple[str, Dict[str, object]]:
        """
        Devolve (cellObjectID, {pmType: pmVal}) a partir de uma indicação KPM
        já decodificada.
        """
        msg = ric_indication_data["indicationMessage"][1]
        cell_object_id = msg.get("cellObjectID", "")
        pm: Dict[str, object] = {}
        for pm_info in msg.get("list-of-PM-Information", []):
            pm_type = pm_info["pmType"][1]
            _, pm_val = pm_info["pmVal"]
            pm[pm_type] = pm_val
        return cell_object_id, pm

    def run_mlb_step(self, ric_indication_data: dict, rmrxapp: RMRXapp, sbuf, meid=None):
        """
        Lê a utilização de PRBs e o CIO ativo informados pela célula, calcula a
        decisão do MLB para este período de controle e envia um RIC Control
        Request de volta à mesma célula só quando a decisão difere do que já
        está ativo (e o CMF a permite).
        """
        cell_object_id, pm = self._extract_cell_pm(ric_indication_data)
        if not pm:
            return  # Não é indicação KPM de célula (p.ex. relatório de CU-UP/CU-CP)

        prb_used = float(pm.get("RRU.PrbUsedDl", 0) or 0)
        prb_avail = float(pm.get("RRU.PrbAvailDl", 0) or 0)
        load = min(1.0, prb_used / prb_avail) if prb_avail > 0 else 0.0

        cio_milli = pm.get("MLB.CioMilliDb")
        current_cio = cio_milli / 1000.0 if cio_milli is not None else None

        # Só informativo: o MRO é dono destes parâmetros; este xApp nunca os escreve.
        hyst_milli = pm.get("MRO.HysteresisMilliDb")
        ttt_ms = pm.get("MRO.TimeToTriggerMs")
        current_hyst = hyst_milli / 1000.0 if hyst_milli is not None else None
        current_ttt = ttt_ms / 1000.0 if ttt_ms is not None else None

        new_cio = load_to_cio(load)

        decisions: List[Tuple[int, float]] = []
        if current_cio is None or abs(new_cio - current_cio) > DECISION_EPSILON:
            decisions.append((RAN_PARAM_CIO, new_cio))

        if self.save_influx:
            try:
                self.send_mlb_influxdb_point(
                    cell_object_id,
                    prb_used,
                    prb_avail,
                    load,
                    current_cio,
                    new_cio,
                    current_hyst,
                    current_ttt,
                )
            except Exception as exc:  # noqa: BLE001
                self.logger.warning(f"Failed to write MLB point to InfluxDB: {exc}")

        if not decisions:
            return

        cell_id = _parse_cell_id(cell_object_id)
        if self._cm_e2control is not None:
            self._control_through_cm(meid, cell_object_id, decisions)
            return
        approved = self._filter_through_cmf(cell_id, decisions)
        if not approved:
            return

        self.logger.info(
            f"Cell {cell_object_id}: load={load:.1%} (prb {prb_used:.0f}/{prb_avail:.0f}) "
            f"-> cio={new_cio}dB (was {current_cio})"
        )

        coded_pdu = self.build_ric_control_pdu(approved)
        rmrxapp.rmr_rts(sbuf, new_payload=coded_pdu, new_mtype=12040)  # RIC Control Request (12040)

    def _filter_through_cmf(
        self, cell_id: Optional[int], decisions: List[Tuple[int, float]]
    ) -> List[Tuple[int, float]]:
        """
        Submete cada decisão (parameter_id, value) ao componente CM
        (CMF_EVALUATE_URL) como mensagem de controle RAN do CMF e mantém só as
        permitidas. Falha de comunicação ou ausência de célula recusa a decisão.
        """
        if cell_id is None:
            return []

        approved: List[Tuple[int, float]] = []
        for parameter_id, value in decisions:
            try:
                resp = requests.post(
                    CMF_EVALUATE_URL,
                    json=cmf_control_message("MLB", cell_id, parameter_id, value),
                    timeout=CMF_TIMEOUT_S,
                    **http_tls_kwargs(),
                )
                payload = resp.json() if resp.status_code == 200 else {}
                allowed = isinstance(payload, dict) and payload.get("allowed") is True
                if resp.status_code == 200 and not allowed:
                    self.logger.info(
                        f"Cell {cell_id}: CMF rejected parameter {parameter_id}={value} "
                        f"({(payload.get('reason', 'no reason given') if isinstance(payload, dict) else 'invalid verdict')})"
                    )
            except (requests.exceptions.RequestException, ValueError) as exc:
                self.logger.warning(f"CMF verdict unavailable ({exc}), blocking control")
                allowed = False
            if allowed:
                approved.append((parameter_id, value))
        return approved

    def _e2_node(self, meid) -> Optional[E2NodeId]:
        """Global E2 Node ID do E2 Node com este MEID, lido do R-NIB (com
        cache; a lista é relida quando o nó não está nela)."""
        if isinstance(meid, (bytes, bytearray)):  # rmr_get_meid devolve bytes
            meid = meid.decode(errors="replace")
        if not meid:
            return None
        if meid not in self._e2_nodes:
            for nb in self._rmrxapp.GetListNodebIds():
                try:
                    self._e2_nodes[nb.inventory_name] = node_id_from_rnib(
                        nb.global_nb_id.plmn_id, nb.global_nb_id.nb_id
                    )
                except ValueError as exc:
                    self.logger.warning(f"E2 node {nb.inventory_name}: {exc}")
        return self._e2_nodes.get(meid)

    def _control_through_cm(self, meid, cell_object_id: str, decisions: List[Tuple[int, float]]):
        """Envia cada decisão num E2 CONTROL da E2_Control_API do CM. O CM
        avalia, envia o RIC Control ao E2 Node e responde; nada sai pelo RMR.
        Falha ou recusa só é registrada: a decisão é refeita na próxima
        indicação, como no caminho HTTP."""
        node = self._e2_node(meid)
        if node is None:
            self.logger.warning(f"Cell {cell_object_id}: E2 node {meid!r} not in R-NIB, control dropped")
            return
        header = encode_control_header()
        for parameter_id, value in decisions:
            outcome = self._cm_e2control.control(node, header, encode_control_message([(parameter_id, value)]))
            if outcome.applied:
                self.logger.info(f"Cell {cell_object_id}: parameter {parameter_id}={value} applied by the CM")
            elif outcome.kind == "error":
                # Sem resposta do CM: a mesma frase do caminho HTTP, que o
                # run_experiment.sh conta (cmfVerdictUnavailable).
                self.logger.warning(f"CMF verdict unavailable ({outcome.detail}), blocking control")
            else:
                self.logger.info(
                    f"Cell {cell_object_id}: CM {outcome.kind} for parameter {parameter_id}={value} ({outcome.detail})"
                )

    def build_ric_control_pdu(self, decisions: List[Tuple[int, float]]) -> bytes:
        """
        Codifica uma PDU E2AP RIC Control Request com uma
        E2SM-RC-ControlMessage-Format1 cuja ranParameters-List traz um
        RANParameter-Item por decisão (parameter_id, value). Os valores vão
        em mili-unidades (mili-dB para o CIO), na convenção decodificada por
        RicControlCallback() em nori-cmf.cc.
        """
        # Header e mensagem E2SM-RC: os mesmos do transporte e2control (cm_client).
        coded_control_header = encode_control_header()
        coded_control_message = encode_control_message(decisions)

        asn1_pdu = E2AP_PDU_Descriptions.E2AP_PDU
        ric_request_msg = (
            "initiatingMessage",
            {
                "procedureCode": 4,
                "criticality": "ignore",
                "value": (
                    "RICcontrolRequest",
                    {
                        "protocolIEs": [
                            {
                                "id": 29,
                                "criticality": "reject",
                                "value": (
                                    "RICrequestID",
                                    {
                                        "ricRequestorID": MLB_REQUESTOR_ID,
                                        "ricInstanceID": 1,
                                    },
                                ),
                            },
                            {
                                "id": 5,
                                "criticality": "reject",
                                "value": ("RANfunctionID", 300),
                            },
                            {
                                "id": 20,
                                "criticality": "reject",
                                "value": ("RICcallProcessID", b"\x00\x01"),
                            },
                            {
                                "id": 22,
                                "criticality": "reject",
                                "value": ("RICcontrolHeader", coded_control_header),
                            },
                            {
                                "id": 23,
                                "criticality": "reject",
                                "value": ("RICcontrolMessage", coded_control_message),
                            },
                        ]
                    },
                ),
            },
        )
        asn1_pdu.set_val(ric_request_msg)
        return asn1_pdu.to_aper()

    # ------------------ INFLUXDB

    def send_influxdb_data(self, data: dict):
        """
        Grava no InfluxDB (medida cell_metrics) todas as métricas de PM da
        célula contidas na indicação KPM decodificada.
        """
        points = []

        # Instante comum a todos os pontos desta indicação
        collection_start_time = datetime.datetime.now(datetime.timezone.utc)

        # Extrai o cellObjectID
        cell_object_id = data["indicationMessage"][1]["cellObjectID"]

        # Métricas de PM da célula
        if "list-of-PM-Information" in data["indicationMessage"][1]:
            for pm_info in data["indicationMessage"][1]["list-of-PM-Information"]:
                pm_type = pm_info["pmType"][1]
                pm_val_type, pm_val = pm_info["pmVal"]

                p = (
                    Point("cell_metrics")
                    .tag("cellObjectID", cell_object_id)
                    .field(pm_type, pm_val)
                    .time(collection_start_time, WritePrecision.NS)
                )
                points.append(p)

        if points:
            self.write_api.write(bucket=self.bucket, record=points)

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
        """
        Registra uma amostra do laço de decisão do MLB por célula e por
        indicação, para que o laço de controle possa ser inspecionado no Grafana
        independentemente do despejo bruto de KPM feito por send_influxdb_data().
        """
        p = (
            Point("mlb_control")
            .tag("cellObjectID", cell_object_id)
            .field("prb_used", prb_used)
            .field("prb_avail", prb_avail)
            .field("load", load)
            .field("new_cio_db", new_cio)
        )
        if current_cio is not None:
            p = p.field("current_cio_db", current_cio)
        if current_hyst is not None:
            p = p.field("current_hysteresis_db", current_hyst)
        if current_ttt is not None:
            p = p.field("current_ttt_s", current_ttt)
        p = p.time(datetime.datetime.now(datetime.timezone.utc), WritePrecision.NS)
        self.write_api.write(bucket=self.bucket, record=[p])

    # ------------------ HANDLERS HTTP

    def resubscribe_handler(self, name: str, path: str, data: bytes, ctype: str):
        """
        Handler da requisição HTTP GET /ric/v1/resubscribe.
        """
        self.logger.info(
            "Received GET /ric/v1/resubscribe request, resubscribing to E2 Nodes"
        )
        # Despachado numa thread em segundo plano, como a chamada inicial de
        # subscribe_to_e2_nodes() em start(): com muitos nós E2 obsoletos ou
        # sem resposta registrados na RIC, um ciclo completo de cancelar +
        # assinar pode passar de um minuto mesmo com timeout por requisição, o
        # que travaria esta thread HTTP o bastante para a liveness probe
        # expirar e o pod ser morto.
        Thread(target=self.resubscribe_to_e2_nodes, daemon=True).start()
        response = xapp_rest.initResponse(
            status=200,  # Status = 200 OK
            response="xApp ACKs resubscription request, resubscribing in the background",
        )  # Monta a resposta HTTP
        return response

    def subscription_response_handler(
        self, name: str, path: str, data: bytes, ctype: str
    ):
        """
        Handler da requisição HTTP POST /ric/v1/subscriptions/response.
        """
        sub_resp = json.loads(data.decode())
        self.logger.info(
            "Received POST /ric/v1/subscriptions/response request with data {}.".format(
                sub_resp
            )
        )
        # O submgr reenvia este callback (p.ex. enquanto um nó E2 demora a
        # responder); um reenvio pode chegar depois que resubscribe_to_e2_nodes()
        # já reconstruiu sub_id_to_node, então o SubscriptionId pode não ser mais
        # conhecido aqui. Ainda assim responde ACK (senão o submgr tentaria para
        # sempre), apenas sem registrá-lo.
        nodeb = self.sub_id_to_node.get(sub_resp["SubscriptionId"])
        if nodeb is None:
            self.logger.warning(
                f"Subscription response for unknown/stale SubscriptionId {sub_resp['SubscriptionId']}, ignoring."
            )
        else:
            self.subscription_responses[nodeb]["SubscriptionInstances"] = sub_resp[
                "SubscriptionInstances"
            ]
        response = xapp_rest.initResponse(
            status=200,  # Status = 200 OK
            response="xApp ACKs the subscription response",
        )  # Monta a resposta HTTP
        return response

    def config_handler(self, name: str, path: str, data: bytes, ctype: str):
        """
        Handler da requisição HTTP GET /ric/v1/config.
        """
        response = xapp_rest.initResponse(
            status=200, response="Config data"  # Status = 200 OK
        )  # Monta a resposta HTTP
        response["payload"] = json.dumps(
            self._rmrxapp._config_data
        )  # Payload = config-file do xApp
        return response

    def liveness_handler(self, name: str, path: str, data: bytes, ctype: str):
        """
        Handler da requisição HTTP GET /ric/v1/health/alive (liveness probe).
        """
        response = xapp_rest.initResponse(
            status=200, response="Liveness"  # Status = 200 OK
        )  # Monta a resposta HTTP
        response["payload"] = json.dumps(
            {"status": "Healthy"}
        )  # Payload = status do xApp
        return response

    def readiness_handler(self, name: str, path: str, data: bytes, ctype: str):
        """
        Handler da requisição HTTP GET /ric/v1/health/ready (readiness probe).
        """
        if self._ready:
            response = xapp_rest.initResponse(
                status=200, response="Readiness"  # Status = 200 OK
            )  # Monta a resposta HTTP
            response["payload"] = json.dumps(
                {"status": "Ready"}
            )  # Payload = status do xApp
        else:
            response = xapp_rest.initResponse(
                status=503, response="Readiness"  # Status = 503 Service Unavailable
            )
            response["payload"] = json.dumps({"status": "Not ready"})
        return response

    # ------------------ JSON DA REQUISIÇÃO DE ASSINATURA

    # Montado à mão para contornar as chaves erradas do objeto SubscriptionParams
    # do xapp-frame Python.
    def generate_subscription_request(
        self, inventory_name, subscription_transaction_id
    ):
        return {
            "SubscriptionId": "",
            "ClientEndpoint": {
                "Host": "service-ricxapp-xappmlb-http.ricxapp",
                "HTTPPort": 8080,
                "RMRPort": 4560,
            },
            "Meid": inventory_name,  # inventory name do nó B
            "RANFunctionID": 200,
            "E2SubscriptionDirectives": {  # Opcional
                "E2TimeoutTimerValue": 2,  # Padrão = 2
                "E2RetryCount": 2,  # Padrão = 2
                "RMRRoutingNeeded": True,  # Padrão = True
            },
            "SubscriptionDetails": [  # Pode conter várias assinaturas
                {
                    "XappEventInstanceId": subscription_transaction_id,  # ID de transação
                    "EventTriggers": [],
                    "ActionToBeSetupList": [
                        {
                            # Action ID próprio deste xApp (MRO 0, MLB 1, ML 2, Focused 3, Attacker 4):
                            # inscrições idênticas de xApps diferentes seriam fundidas pelo submgr,
                            # cujo caminho de merge trava a Near-RT RIC da VM; o nori-cmf.cc envia
                            # cada indicação KPM a todas as inscrições da célula.
                            "ActionID": 1,
                            "ActionType": "report",
                            "ActionDefinition": [],
                            "SubsequentAction": {
                                "SubsequentActionType": "continue",
                                "TimeToWait": "w10ms",  # Padrão = "zero"
                            },
                        }
                    ],
                }
            ],
        }


def _parse_cell_id(cell_object_id: str) -> Optional[int]:
    """Extrai o ID numérico da célula; o nori-cmf.cc nomeia as células
    "NRCellDU_<id>". Devolve None se o nome não seguir esse formato."""
    try:
        return int(cell_object_id.rsplit("_", 1)[1])
    except (IndexError, ValueError):
        return None
