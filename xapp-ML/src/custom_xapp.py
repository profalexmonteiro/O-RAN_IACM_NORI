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
from ricxappframe import xapp_rest
from ricxappframe.entities.rnib.nb_identity_pb2 import NbIdentity

# Imports de outras bibliotecas
from threading import Thread
import signal
import json
import os
import requests
from typing import Dict, List, Optional, Tuple
import datetime
from influxdb_client import InfluxDBClient, Point, WritePrecision


# ---------------------------------------------------------------------------
# Lógica de decisão do MLxApp (baseada no simulador CHORD — MLxApp)
#
# Diferentemente do MLB, que usa diretamente a carga medida na indicação KPM,
# o MLxApp lê uma *estimativa* de carga por célula publicada no namespace
# "kpimon" do SDL (chave "load:<cell_id>") com fallback para a carga da
# indicação KPM, e propõe passos de ±1 dB no CIO quando o risco
# (load_estimate - 0.5) se afasta de 0 por mais de 0.1.
# ---------------------------------------------------------------------------

SDL_KPIMON_NAMESPACE = os.environ.get("SDL_KPIMON_NAMESPACE", "kpimon")


def compute_ml_cio(load_estimate: float, current_cio: float) -> float:
    """Calcula o novo CIO [dB] a partir da estimativa de carga lida do SDL.

    Reproduz MLxApp.computeDecisions() do simulador CHORD:
      risk = load_estimate - 0.5
      if risk > 0.1:  new_cio = max(-6.0, current_cio - 1.0)
      elif risk < -0.1: new_cio = min(6.0, current_cio + 1.0)
    """
    risk = load_estimate - 0.5
    if risk > 0.1:
        return max(-6.0, current_cio - 1.0)
    if risk < -0.1:
        return min(6.0, current_cio + 1.0)
    return current_cio


# IDs de parâmetro RAN, na convenção de RicControlCallback() em nori-cmf.cc.
RAN_PARAM_CIO = 1  # HOMeasurementOffset, escrito por este xApp
RAN_PARAM_HYSTERESIS = 2  # HOHysteresis, escrito pelo xApp MRO (só leitura aqui)
RAN_PARAM_TTT = 3  # HOTimeToTrigger, escrito pelo xApp MRO (só leitura aqui)

# ricRequestorID das requisições de controle emitidas por este xApp.
ML_REQUESTOR_ID = 1006

DECISION_EPSILON = 1e-6

CMF_EVALUATE_URL = os.environ.get(
    "CMF_EVALUATE_URL", "http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate"
)
CMF_TIMEOUT_S = 2
CMF_CONTROL_TIMESPAN_MS = int(os.environ.get("CMF_CONTROL_TIMESPAN_MS", "500"))
CMF_SOURCE_NAME = os.environ.get("CMF_SOURCE_NAME", "ML")
CMF_PARAMETER_NAMES = {
    RAN_PARAM_CIO: "HOMeasurementOffset",
    RAN_PARAM_HYSTERESIS: "HOHysteresis",
    RAN_PARAM_TTT: "HOTimeToTrigger",
}
_WEEKDAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")


def cmf_timestamp(now: Optional[datetime.datetime] = None) -> str:
    """Carimbo de data/hora UTC no formato dos templates do CMF."""
    now = now or datetime.datetime.now(datetime.timezone.utc)
    return (
        f"{_WEEKDAYS[now.weekday()]} {_MONTHS[now.month - 1]} {now.day:02d} "
        f"{now.hour:02d}:{now.minute:02d}:{now.second:02d}.{now.microsecond // 1000:03d} {now.year}"
    )


def cmf_control_message(
    source: str, cell_id: int, parameter_id: int, value: float,
    now: Optional[datetime.datetime] = None,
) -> dict:
    """Monta a mensagem de controle RAN do CMF (passo DCD1/ICD1) para uma decisão."""
    return {
        "source": source,
        "command": "Modify",
        "targetParameter": CMF_PARAMETER_NAMES.get(parameter_id, f"RANParameter-{parameter_id}"),
        "targetValue": str(value),
        "targetCell": str(cell_id),
        "timestamp": cmf_timestamp(now),
        "controlTimespan": str(CMF_CONTROL_TIMESPAN_MS),
        "cellId": cell_id,
        "parameterId": parameter_id,
        "value": value,
    }


class XappMl:
    """
    xApp baseado em ML (MLxApp) para o módulo ns-3 NORI / nori-cmf.

    Assina a função RAN KPM (200) de todo nó E2 registrado. A cada RIC
    Indication, lê a estimativa de carga da célula no namespace "kpimon" do
    SDL (com fallback para a utilização de PRBs da indicação KPM), calcula o
    ajuste de CIO (±1 dB) e, quando difere do valor atual da célula e é
    aprovado pelo CMF, envia um RIC Control Request na função RAN Control (300).
    """

    def __init__(self):
        self.save_influx = True
        self.logger = Logger(name="XappMl", level=Level.DEBUG)
        self.logger.info("Initializing the ML xApp.")

        self._shutdown = False
        self._ready = False
        self.subscription_responses: Dict[str, Dict] = {}
        self.sub_id_to_node: Dict[str, str] = {}

        # Transporte até o CM (cm_client.py): "http" (avaliação + rmr_rts, o
        # comportamento das campanhas) ou "e2control" (E2_Control_API gRPC: o
        # CM avalia e envia o RIC Control).
        self._e2_nodes: Dict[str, E2NodeId] = {}  # MEID -> Global E2 Node ID (R-NIB)
        self._cm_e2control: Optional[E2ControlClient] = None
        if CM_TRANSPORT == TRANSPORT_E2CONTROL:
            self._cm_e2control = E2ControlClient(source=CMF_SOURCE_NAME)
            self.logger.info("Controls go through the CM E2 Control API (gRPC).")
        elif CM_TRANSPORT != "http":
            raise ValueError(f"CM_TRANSPORT={CM_TRANSPORT!r}: use http or e2control")

        self._rmrxapp = RMRXapp(
            default_handler=self.default_rmr_handler,
            config_handler=self.config_change_handler,
            post_init=self.post_init,
            rmr_port=4560,
            rmr_wait_for_ready=True,
            use_fake_sdl=False,
        )

        self._rmrxapp.register_callback(
            handler=self.ric_indication_handler, message_type=12050
        )

        signal.signal(signal.SIGTERM, self._handle_signal)
        signal.signal(signal.SIGQUIT, self._handle_signal)
        signal.signal(signal.SIGINT, self._handle_signal)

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

        self._ready = True
        self.logger.info("xApp is ready.")

        if self.save_influx:
            url = "http://influxdb-influxdb2.influxdb.svc.cluster.local:8086"
            token = "admin"
            org = "openranbr"
            self.bucket = "openranbr"
            self.client = InfluxDBClient(url=url, token=token, org=org)
            self.write_api = self.client.write_api()

    # ------------------ INÍCIO E PARADA

    def start(self):
        self.log_gnbs()
        Thread(target=self.subscribe_to_e2_nodes).start()
        self._rmrxapp.run()

    def stop(self):
        self._shutdown = True
        self.unsubscribe_from_e2_nodes()
        self.logger.info("Calling framework termination to unregister the xApp from AppMgr.")
        self._rmrxapp.stop()
        self.http_server.stop()
        if self._cm_e2control is not None:
            self._cm_e2control.close()

    # ------------------ FUNÇÕES INTERNAS DO RMRXAPP

    def config_change_handler(self, rmrxapp: RMRXapp, json_data: dict):
        self.logger.info("Detected a config change event.")
        rmrxapp._config_data = json_data
        self.logger.debug("New config data: {}.".format(json_data))

    def post_init(self, rmrxapp: RMRXapp):
        self.logger.info("Post initialization called.")

    # ------------------ NÓS E2

    def log_gnbs(self):
        nbid_list = self._rmrxapp.GetListNodebIds()
        if len(nbid_list) == 0:
            self.logger.info("No gNBs registered.")
            return
        for nbid in nbid_list:
            self.logger.info(
                f"Registered gNB: {nbid.inventory_name}, connection status: {nbid.connection_status}"
            )

    def subscribe_to_e2_nodes(self):
        e2_nodes = self._rmrxapp.GetListNodebIds()
        sub_trs_id = self._rmrxapp.sdl_get(
            namespace="xappml", key="subscription_transaction_id"
        )
        if sub_trs_id is None:
            sub_trs_id = 56321
        for node in e2_nodes:
            self.logger.info(f"Subscribing to node {node.inventory_name}")
            subscription_req = self.generate_subscription_request(
                node.inventory_name, sub_trs_id
            )
            self.logger.debug(f"Subscription request: {subscription_req}")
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
            if int(resp.status_code / 100) != 2:
                self.logger.error(
                    f"Failed to subscribe to node {node.inventory_name}. Status code: {resp.status_code}, reason: {resp.reason}"
                )
                continue
            data = resp.json()
            self.sub_id_to_node[data["SubscriptionId"]] = node.inventory_name
            self.subscription_responses[node.inventory_name] = data
            self.logger.debug(
                f"Subscription response from {node.inventory_name}: status = {resp.status_code}, reason = {resp.reason}, data = {data}"
            )
            sub_trs_id += 1
            self._rmrxapp.sdl_set(
                namespace="xappml",
                key="subscription_transaction_id",
                value=sub_trs_id,
            )

    def unsubscribe_from_e2_nodes(self):
        for sub_id in list(self.sub_id_to_node.keys()):
            try:
                resp = requests.delete(
                    f"http://service-ricplt-submgr-http.ricplt.svc.cluster.local:8088/ric/v1/subscriptions/{sub_id}",
                    timeout=10,
                )
            except requests.exceptions.RequestException as exc:
                self.logger.warning(f"Unsubscribe request for {sub_id} failed: {exc}")
                continue
            if int(resp.status_code / 100) != 2:
                self.logger.error(
                    f"Failed to unsubscribe from {sub_id}. Status code: {resp.status_code}, reason: {resp.reason}"
                )
        self.sub_id_to_node.clear()
        self.subscription_responses.clear()

    def resubscribe_to_e2_nodes(self):
        self.unsubscribe_from_e2_nodes()
        self.subscribe_to_e2_nodes()

    # ------------------ HANDLERS DE SINAIS

    def _handle_signal(self, signum: int, frame):
        self.logger.info(
            "Received signal {} to stop the xApp.".format(signal.Signals(signum).name)
        )
        self.stop()

    # ------------------ HANDLERS DE MENSAGENS RMR

    def default_rmr_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
        self.logger.info("Received RMR message with summary: {}.".format(summary))
        rmrxapp.rmr_free(sbuf)

    def ric_indication_handler(self, rmrxapp: RMRXapp, summary: dict, sbuf):
        msg = summary["payload"]

        pdu = E2AP_PDU_Descriptions.E2AP_PDU
        pdu.from_aper(msg)
        decoded_pdu = pdu.get_val()

        ric_indication_header_msg = decoded_pdu[1]["value"][1]["protocolIEs"][5]["value"][1]
        ric_indication_message_msg = decoded_pdu[1]["value"][1]["protocolIEs"][6]["value"][1]
        ric_indication_header = E2SM_KPM_RC.E2SM_KPM_IndicationHeader
        ric_indication_message = E2SM_KPM_RC.E2SM_KPM_IndicationMessage
        ric_indication_header.from_aper(ric_indication_header_msg)
        ric_indication_message.from_aper(ric_indication_message_msg)
        ric_indication_data = {
            "indicationHeader": ric_indication_header.get_val(),
            "indicationMessage": ric_indication_message.get_val(),
        }

        if self.save_influx:
            try:
                self.send_influxdb_data(ric_indication_data)
            except Exception as exc:  # noqa: BLE001
                self.logger.warning(f"Failed to write to InfluxDB: {exc}")

        self.run_ml_step(ric_indication_data, rmrxapp, sbuf, summary.get(rmr.RMR_MS_MEID))
        rmrxapp.rmr_free(sbuf)

    # ------------------ LAÇO DE DECISÃO DO ML

    def _extract_cell_pm(self, ric_indication_data: dict) -> Tuple[str, Dict[str, object]]:
        msg = ric_indication_data["indicationMessage"][1]
        cell_object_id = msg.get("cellObjectID", "")
        pm: Dict[str, object] = {}
        for pm_info in msg.get("list-of-PM-Information", []):
            pm_type = pm_info["pmType"][1]
            _, pm_val = pm_info["pmVal"]
            pm[pm_type] = pm_val
        return cell_object_id, pm

    def _read_sdl_load_estimate(self, cell_id: Optional[int], fallback_load: float) -> float:
        """Lê a estimativa de carga do namespace 'kpimon' no SDL.

        Se a chave não existir ou o SDL estiver indisponível, retorna `fallback_load`.
        """
        if cell_id is None:
            return fallback_load
        try:
            val = self._rmrxapp.sdl_get(
                namespace=SDL_KPIMON_NAMESPACE, key=f"load:{cell_id}"
            )
            if val is not None:
                return float(val)
        except Exception as exc:  # noqa: BLE001
            self.logger.warning(f"SDL read failed for cell {cell_id}: {exc}")
        return fallback_load

    def run_ml_step(self, ric_indication_data: dict, rmrxapp: RMRXapp, sbuf, meid=None):
        cell_object_id, pm = self._extract_cell_pm(ric_indication_data)
        if not pm:
            return

        prb_used = float(pm.get("RRU.PrbUsedDl", 0) or 0)
        prb_avail = float(pm.get("RRU.PrbAvailDl", 0) or 0)
        true_load = min(1.0, prb_used / prb_avail) if prb_avail > 0 else 0.0

        cell_id = _parse_cell_id(cell_object_id)
        load_estimate = self._read_sdl_load_estimate(cell_id, true_load)

        cio_milli = pm.get("MLB.CioMilliDb")
        current_cio = cio_milli / 1000.0 if cio_milli is not None else None
        base_cio = current_cio if current_cio is not None else 0.0
        new_cio = compute_ml_cio(load_estimate, base_cio)

        decisions: List[Tuple[int, float]] = []
        if current_cio is None or abs(new_cio - current_cio) > DECISION_EPSILON:
            decisions.append((RAN_PARAM_CIO, new_cio))

        if self.save_influx:
            try:
                self.send_ml_influxdb_point(
                    cell_object_id,
                    prb_used,
                    prb_avail,
                    true_load,
                    load_estimate,
                    current_cio,
                    new_cio,
                )
            except Exception as exc:  # noqa: BLE001
                self.logger.warning(f"Failed to write ML point to InfluxDB: {exc}")

        if not decisions:
            return

        if self._cm_e2control is not None:
            self._control_through_cm(meid, cell_object_id, decisions)
            return
        approved = self._filter_through_cmf(cell_id, decisions)
        if not approved:
            return

        self.logger.info(
            f"Cell {cell_object_id}: true_load={true_load:.1%} sdl_load={load_estimate:.1%} "
            f"-> cio={new_cio}dB (was {current_cio})"
        )

        coded_pdu = self.build_ric_control_pdu(approved)
        rmrxapp.rmr_rts(sbuf, new_payload=coded_pdu, new_mtype=12040)

    def _filter_through_cmf(
        self, cell_id: Optional[int], decisions: List[Tuple[int, float]]
    ) -> List[Tuple[int, float]]:
        """
        Submete cada decisão (parameter_id, value) ao componente CM
        (CMF_EVALUATE_URL) como mensagem de controle RAN do CMF e mantém só as
        permitidas. Falha de comunicação ou ausência de célula recusa a decisão
        (fail-closed, como o MRO e o MLB).
        """
        if cell_id is None:
            return []

        approved: List[Tuple[int, float]] = []
        for parameter_id, value in decisions:
            try:
                resp = requests.post(
                    CMF_EVALUATE_URL,
                    json=cmf_control_message(CMF_SOURCE_NAME, cell_id, parameter_id, value),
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
                                        "ricRequestorID": ML_REQUESTOR_ID,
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
        points = []
        collection_start_time = datetime.datetime.now(datetime.timezone.utc)
        cell_object_id = data["indicationMessage"][1]["cellObjectID"]

        if "list-of-PM-Information" in data["indicationMessage"][1]:
            for pm_info in data["indicationMessage"][1]["list-of-PM-Information"]:
                pm_type = pm_info["pmType"][1]
                _, pm_val = pm_info["pmVal"]
                p = (
                    Point("cell_metrics")
                    .tag("cellObjectID", cell_object_id)
                    .field(pm_type, pm_val)
                    .time(collection_start_time, WritePrecision.NS)
                )
                points.append(p)

        if points:
            self.write_api.write(bucket=self.bucket, record=points)

    def send_ml_influxdb_point(
        self,
        cell_object_id: str,
        prb_used: float,
        prb_avail: float,
        true_load: float,
        load_estimate: float,
        current_cio: Optional[float],
        new_cio: float,
    ):
        p = (
            Point("ml_control")
            .tag("cellObjectID", cell_object_id)
            .field("prb_used", prb_used)
            .field("prb_avail", prb_avail)
            .field("true_load", true_load)
            .field("load_estimate", load_estimate)
            .field("risk", load_estimate - 0.5)
            .field("new_cio_db", new_cio)
        )
        if current_cio is not None:
            p = p.field("current_cio_db", current_cio)
        p = p.time(datetime.datetime.now(datetime.timezone.utc), WritePrecision.NS)
        self.write_api.write(bucket=self.bucket, record=[p])

    # ------------------ HANDLERS HTTP

    def resubscribe_handler(self, name: str, path: str, data: bytes, ctype: str):
        self.logger.info(
            "Received GET /ric/v1/resubscribe request, resubscribing to E2 Nodes"
        )
        Thread(target=self.resubscribe_to_e2_nodes, daemon=True).start()
        return xapp_rest.initResponse(
            status=200,
            response="xApp ACKs resubscription request, resubscribing in the background",
        )

    def subscription_response_handler(
        self, name: str, path: str, data: bytes, ctype: str
    ):
        sub_resp = json.loads(data.decode())
        self.logger.info(
            "Received POST /ric/v1/subscriptions/response request with data {}.".format(
                sub_resp
            )
        )
        nodeb = self.sub_id_to_node.get(sub_resp["SubscriptionId"])
        if nodeb is None:
            self.logger.warning(
                f"Subscription response for unknown/stale SubscriptionId {sub_resp['SubscriptionId']}, ignoring."
            )
        else:
            self.subscription_responses[nodeb]["SubscriptionInstances"] = sub_resp[
                "SubscriptionInstances"
            ]
        return xapp_rest.initResponse(
            status=200,
            response="xApp ACKs the subscription response",
        )

    def config_handler(self, name: str, path: str, data: bytes, ctype: str):
        response = xapp_rest.initResponse(status=200, response="Config data")
        response["payload"] = json.dumps(self._rmrxapp._config_data)
        return response

    def liveness_handler(self, name: str, path: str, data: bytes, ctype: str):
        response = xapp_rest.initResponse(status=200, response="Liveness")
        response["payload"] = json.dumps({"status": "Healthy"})
        return response

    def readiness_handler(self, name: str, path: str, data: bytes, ctype: str):
        if self._ready:
            response = xapp_rest.initResponse(status=200, response="Readiness")
            response["payload"] = json.dumps({"status": "Ready"})
        else:
            response = xapp_rest.initResponse(status=503, response="Readiness")
            response["payload"] = json.dumps({"status": "Not ready"})
        return response

    # ------------------ JSON DA REQUISIÇÃO DE ASSINATURA

    def generate_subscription_request(
        self, inventory_name, subscription_transaction_id
    ):
        return {
            "SubscriptionId": "",
            "ClientEndpoint": {
                "Host": "service-ricxapp-xappml-http.ricxapp",
                "HTTPPort": 8080,
                "RMRPort": 4560,
            },
            "Meid": inventory_name,
            "RANFunctionID": 200,
            "E2SubscriptionDirectives": {
                "E2TimeoutTimerValue": 2,
                "E2RetryCount": 2,
                "RMRRoutingNeeded": True,
            },
            "SubscriptionDetails": [
                {
                    "XappEventInstanceId": subscription_transaction_id,
                    "EventTriggers": [],
                    "ActionToBeSetupList": [
                        {
                            # Action ID próprio deste xApp (MRO 0, MLB 1, ML 2, Focused 3, Attacker 4):
                            # inscrições idênticas de xApps diferentes seriam fundidas pelo submgr,
                            # cujo caminho de merge trava a Near-RT RIC da VM; o nori-cmf.cc envia
                            # cada indicação KPM a todas as inscrições da célula.
                            "ActionID": 2,
                            "ActionType": "report",
                            "ActionDefinition": [],
                            "SubsequentAction": {
                                "SubsequentActionType": "continue",
                                "TimeToWait": "w10ms",
                            },
                        }
                    ],
                }
            ],
        }


def _parse_cell_id(cell_object_id: str) -> Optional[int]:
    """Extrai o ID numérico da célula; o nori-cmf.cc nomeia as células 'NRCellDU_<id>'."""
    try:
        return int(cell_object_id.rsplit("_", 1)[1])
    except (IndexError, ValueError):
        return None
