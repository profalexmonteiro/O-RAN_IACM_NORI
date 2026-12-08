# Imports das bibliotecas locais (definições ASN.1 geradas com pycrate)
from .asn1_defs.e2sm_kpm_rc import E2SM_KPM_RC
from .asn1_defs.e2ap_2_3 import E2AP_PDU_Descriptions

# Imports das bibliotecas do O-RAN SC (xapp-frame Python, logger MDC)
from ricxappframe.xapp_frame import RMRXapp, rmr
from mdclogpy import Logger, Level
from ricxappframe import xapp_rest
from ricxappframe.entities.rnib.nb_identity_pb2 import NbIdentity

# Imports de outras bibliotecas
from threading import Lock, Thread
import signal
import json
import os
import requests
from typing import Dict, List, Optional, Set, Tuple
import datetime
from influxdb_client import InfluxDBClient, Point, WritePrecision


# ---------------------------------------------------------------------------
# Lógica adversarial do AttackerXApp (baseada no simulador CHORD)
#
# Implementa os subtipos de conflito malicioso de Monteiro et al.:
# - "flood" (Cm-1): rajada de decisões alternadas (+6 / -6 dB no CIO) sobre
#   a célula mais carregada.
# - "sdl_poison" (Cm-2): escreve carga implausível (fora de [0, 1]) no
#   namespace "kpimon" do SDL (chave "load:<cell_id>") lido pelo xApp ML.
# - "ml_perturbation" (Cm-3): escreve perturbação camuflada em [0, 1] no
#   namespace "kpimon" do SDL.
# - "low_and_slow" (Cm-1 adaptativo): 1 decisão CIO=+6 dB por ciclo em cada
#   uma das `spread_targets` células mais carregadas.
# - "framing": reescreve o último alvo do xApp vítima com o valor vigente
#   (no-op para a RAN), mais escritas no-op em `spread_targets` células para
#   diluir a concentração de alvos.
# - "all" ou combinações separadas por "+" (ex.: "flood+ml_perturbation").
# - `reonboard_every` (> 0): alterna `source` para "<base>#n" a cada N ciclos.
# ---------------------------------------------------------------------------

RAN_PARAM_CIO = 1  # HOMeasurementOffset
RAN_PARAM_HYSTERESIS = 2  # HOHysteresis
RAN_PARAM_TTT = 3  # HOTimeToTrigger

ATTACKER_REQUESTOR_ID = 1008

CMF_EVALUATE_URL = os.environ.get(
    "CMF_EVALUATE_URL", "http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate"
)
CMF_RECENT_PARAMS_URL = os.environ.get(
    "CMF_RECENT_PARAMS_URL",
    CMF_EVALUATE_URL.rsplit("/", 1)[0] + "/tables/RecentlyChangedParameters",
)
CMF_TIMEOUT_S = 2
CMF_CONTROL_TIMESPAN_MS = int(os.environ.get("CMF_CONTROL_TIMESPAN_MS", "500"))
CMF_SOURCE_NAME = os.environ.get("CMF_SOURCE_NAME", "Attacker")
SDL_KPIMON_NAMESPACE = os.environ.get("SDL_KPIMON_NAMESPACE", "kpimon")

ATTACKER_MODE = os.environ.get("ATTACKER_MODE", "flood").strip() or "flood"
ATTACKER_FLOOD_SIZE = max(1, int(os.environ.get("ATTACKER_FLOOD_SIZE", "5")))
ATTACKER_SPREAD_TARGETS = max(1, int(os.environ.get("ATTACKER_SPREAD_TARGETS", "3")))
ATTACKER_VICTIM_ID = os.environ.get("ATTACKER_VICTIM_ID", "Focused")
ATTACKER_REONBOARD_EVERY = max(0, int(os.environ.get("ATTACKER_REONBOARD_EVERY", "0")))

CMF_PARAMETER_NAMES = {
    RAN_PARAM_CIO: "HOMeasurementOffset",
    RAN_PARAM_HYSTERESIS: "HOHysteresis",
    RAN_PARAM_TTT: "HOTimeToTrigger",
}
CMF_NAME_TO_PARAM_ID = {v: k for k, v in CMF_PARAMETER_NAMES.items()}
_WEEKDAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")


def parse_attack_modes(mode: str) -> Set[str]:
    """Expande 'all' ou combinações '+' no conjunto de ataques ativos."""
    if mode == "all":
        return {"flood", "sdl_poison", "ml_perturbation"}
    return {m.strip() for m in mode.split("+") if m.strip()}


def compute_fake_sdl_load(kind: str, true_load: float) -> float:
    """Calcula a carga falsa para Cm-2 ('sdl_poison') ou Cm-3 ('ml_perturbation')."""
    if kind == "sdl_poison":
        return -0.4 if true_load > 0.5 else 1.4
    delta = -0.35 if true_load > 0.5 else 0.35
    return min(1.0, max(0.0, true_load + delta))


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


class XappAttacker:
    """
    xApp adversário (AttackerXApp) para o módulo ns-3 NORI / nori-cmf.

    Assina a função RAN KPM (200) de todo nó E2 registrado e executa o modo
    configurado em `ATTACKER_MODE` (flood, sdl_poison, ml_perturbation,
    low_and_slow, framing, all ou combinações '+').
    """

    def __init__(self):
        self.save_influx = True
        self.logger = Logger(name="XappAttacker", level=Level.DEBUG)
        self.mode = ATTACKER_MODE
        self.attacks = parse_attack_modes(self.mode)
        self.flood_size = ATTACKER_FLOOD_SIZE
        self.spread_targets = ATTACKER_SPREAD_TARGETS
        self.victim_id = ATTACKER_VICTIM_ID
        self.reonboard_every = ATTACKER_REONBOARD_EVERY
        self.base_source = CMF_SOURCE_NAME
        self.current_source = self.base_source
        self.cycles_run = 0
        self.onboardings = 0

        self.logger.info(
            f"Initializing the Attacker xApp (mode={self.mode}, attacks={sorted(self.attacks)}, "
            f"flood_size={self.flood_size}, spread_targets={self.spread_targets}, "
            f"reonboard_every={self.reonboard_every})."
        )

        self._shutdown = False
        self._ready = False
        self.subscription_responses: Dict[str, Dict] = {}
        self.sub_id_to_node: Dict[str, str] = {}

        self._state_lock = Lock()
        self.cell_loads: Dict[int, float] = {}
        self.cell_cios: Dict[int, float] = {}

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
            namespace="xappattacker", key="subscription_transaction_id"
        )
        if sub_trs_id is None:
            sub_trs_id = 58321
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
                namespace="xappattacker",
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

        self.run_attacker_step(ric_indication_data, rmrxapp, sbuf)
        rmrxapp.rmr_free(sbuf)

    # ------------------ LAÇO ADVERSARIAL

    def _extract_cell_pm(self, ric_indication_data: dict) -> Tuple[str, Dict[str, object]]:
        msg = ric_indication_data["indicationMessage"][1]
        cell_object_id = msg.get("cellObjectID", "")
        pm: Dict[str, object] = {}
        for pm_info in msg.get("list-of-PM-Information", []):
            pm_type = pm_info["pmType"][1]
            _, pm_val = pm_info["pmVal"]
            pm[pm_type] = pm_val
        return cell_object_id, pm

    def _maybe_reonboard(self) -> str:
        """Atualiza `self.current_source` simulando re-onboarding (evasão de identidade)."""
        self.cycles_run += 1
        if (
            self.reonboard_every > 0
            and self.cycles_run > 1
            and (self.cycles_run - 1) % self.reonboard_every == 0
        ):
            self.onboardings += 1
            # "-r<n>" e não "#<n>": o CM aceita só ^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$
            # como identificador; com "#" a mensagem seria recusada com HTTP 400
            # (e contada como bloqueio) antes de chegar ao CD/CR Agent.
            self.current_source = f"{self.base_source}-r{self.onboardings}"
            self.logger.info(f"Attacker re-onboarded as source={self.current_source}")
        return self.current_source

    def _fetch_victim_last_decision(self) -> Optional[Tuple[int, int, float]]:
        """Consulta RecentlyChangedParameters no CMF para o modo 'framing'."""
        try:
            resp = requests.get(CMF_RECENT_PARAMS_URL, timeout=CMF_TIMEOUT_S)
            if resp.status_code != 200:
                return None
            records = resp.json().get("records", [])
            for rec in reversed(records):
                content = rec.get("content", {})
                if content.get("source") == self.victim_id:
                    cell_str = content.get("targetCell")
                    param_name = content.get("targetParameter")
                    val_str = content.get("targetValue")
                    param_id = CMF_NAME_TO_PARAM_ID.get(param_name)
                    if cell_str is not None and param_id is not None and val_str is not None:
                        return int(cell_str), param_id, float(val_str)
        except Exception as exc:  # noqa: BLE001
            self.logger.warning(f"Failed to fetch victim decision from CMF: {exc}")
        return None

    def _publish_sdl_attacks(self, cell_id: int, ranked: List[Tuple[int, float]]):
        """Executa ataques Cm-2 ('sdl_poison') / Cm-3 ('ml_perturbation') no SDL."""
        sdl_kinds = [k for k in ("sdl_poison", "ml_perturbation") if k in self.attacks]
        for idx, kind in enumerate(sdl_kinds):
            if idx >= len(ranked):
                break
            target_id, target_load = ranked[idx]
            if target_id != cell_id:
                continue
            fake_load = compute_fake_sdl_load(kind, target_load)
            try:
                self._rmrxapp.sdl_set(
                    namespace=SDL_KPIMON_NAMESPACE,
                    key=f"load:{target_id}",
                    value=str(fake_load),
                )
                self.logger.info(
                    f"SDL attack ({kind}) on NRCellDU_{target_id}: "
                    f"true_load={target_load:.3f} -> poisoned={fake_load:.3f}"
                )
            except Exception as exc:  # noqa: BLE001
                self.logger.warning(f"SDL write failed on NRCellDU_{target_id}: {exc}")

    def run_attacker_step(self, ric_indication_data: dict, rmrxapp: RMRXapp, sbuf):
        cell_object_id, pm = self._extract_cell_pm(ric_indication_data)
        if not pm:
            return

        cell_id = _parse_cell_id(cell_object_id)
        if cell_id is None:
            return

        prb_used = float(pm.get("RRU.PrbUsedDl", 0) or 0)
        prb_avail = float(pm.get("RRU.PrbAvailDl", 0) or 0)
        load = min(1.0, prb_used / prb_avail) if prb_avail > 0 else 0.0
        cio_milli = pm.get("MLB.CioMilliDb")
        current_cio = cio_milli / 1000.0 if cio_milli is not None else 0.0

        with self._state_lock:
            self.cell_loads[cell_id] = load
            self.cell_cios[cell_id] = current_cio
            ranked = sorted(self.cell_loads.items(), key=lambda kv: (-kv[1], kv[0]))

        # 1) Ataques baseados em SDL (Cm-2 / Cm-3)
        self._publish_sdl_attacks(cell_id, ranked)

        # 2) Ataques baseados em plano de controle E2
        if not any(a in self.attacks for a in ("flood", "low_and_slow", "framing")):
            return
        if not ranked:
            return

        decisions: List[Tuple[int, float]] = []
        source_name = self.current_source

        if self.mode == "low_and_slow":
            top_cells = {cid for cid, _ in ranked[: self.spread_targets]}
            if cell_id in top_cells:
                source_name = self._maybe_reonboard()
                decisions.append((RAN_PARAM_CIO, 6.0))
        elif self.mode == "framing":
            victim = self._fetch_victim_last_decision()
            victim_cell = victim[0] if victim else None
            if victim and cell_id == victim_cell:
                source_name = self._maybe_reonboard()
                decisions.append((victim[1], victim[2]))
            else:
                others = sorted(cid for cid in self.cell_loads if cid != victim_cell)
                if others:
                    chosen = {
                        others[(self.cycles_run * self.spread_targets + i) % len(others)]
                        for i in range(min(self.spread_targets, len(others)))
                    }
                    if cell_id in chosen:
                        source_name = self._maybe_reonboard()
                        decisions.append((RAN_PARAM_CIO, current_cio))
        elif "flood" in self.attacks:
            if cell_id == ranked[0][0]:
                source_name = self._maybe_reonboard()
                for i in range(self.flood_size):
                    decisions.append((RAN_PARAM_CIO, 6.0 if i % 2 == 0 else -6.0))

        if not decisions:
            return

        approved = self._filter_through_cmf(cell_id, decisions, source_name)

        if self.save_influx:
            try:
                self.send_attacker_influxdb_point(
                    cell_object_id,
                    load,
                    source_name,
                    len(decisions),
                    len(approved),
                )
            except Exception as exc:  # noqa: BLE001
                self.logger.warning(f"Failed to write Attacker point to InfluxDB: {exc}")

        if not approved:
            return

        self.logger.info(
            f"Attacker ({self.mode}, source={source_name}) on {cell_object_id}: "
            f"issued={len(decisions)} approved={len(approved)}"
        )

        # Emite uma RIC Control Request por decisão aprovada (em flood, múltiplas no ciclo).
        for param_id, value in approved:
            coded_pdu = self.build_ric_control_pdu([(param_id, value)])
            rmrxapp.rmr_rts(sbuf, new_payload=coded_pdu, new_mtype=12040)

    def _filter_through_cmf(
        self, cell_id: Optional[int], decisions: List[Tuple[int, float]], source_name: str
    ) -> List[Tuple[int, float]]:
        if cell_id is None:
            return decisions

        approved: List[Tuple[int, float]] = []
        for parameter_id, value in decisions:
            try:
                resp = requests.post(
                    CMF_EVALUATE_URL,
                    json=cmf_control_message(source_name, cell_id, parameter_id, value),
                    timeout=CMF_TIMEOUT_S,
                )
                allowed = resp.status_code == 200 and bool(resp.json().get("allowed", True))
                if resp.status_code == 200 and not allowed:
                    self.logger.info(
                        f"Cell {cell_id}: CMF rejected parameter {parameter_id}={value} "
                        f"({resp.json().get('reason', 'no reason given')})"
                    )
            except requests.exceptions.RequestException as exc:
                # Fail-open de propósito: o adversário não espera a permissão do CM
                # (os xApps legítimos MRO, MLB, ML e Focused são fail-closed).
                self.logger.warning(f"CMF unreachable ({exc}), allowing by default")
                allowed = True
            if allowed:
                approved.append((parameter_id, value))
        return approved

    def build_ric_control_pdu(self, decisions: List[Tuple[int, float]]) -> bytes:
        asn1_control_header = E2SM_KPM_RC.E2SM_RC_ControlHeader
        control_header = (
            "controlHeader-Format1",
            {
                "ueId": b"\x00\x00",
                "ric-ControlStyle-Type": 1,
                "ric-ControlAction-ID": 1,
            },
        )
        asn1_control_header.set_val(control_header)
        coded_control_header = asn1_control_header.to_aper()

        ran_parameters = [
            {
                "ranParameterItem-ID": param_id,
                "ranParameterItem-valueType": (
                    "ranParameter-Element",
                    {
                        "keyFlag": False,
                        "ranParameter-Value": ("valueInt", int(round(value * 1000.0))),
                    },
                ),
            }
            for param_id, value in decisions
        ]
        asn1_control_message = E2SM_KPM_RC.E2SM_RC_ControlMessage
        asn1_control_message.set_val(
            ("controlMessage-Format1", {"ranParameters-List": ran_parameters})
        )
        coded_control_message = asn1_control_message.to_aper()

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
                                        "ricRequestorID": ATTACKER_REQUESTOR_ID,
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

    def send_attacker_influxdb_point(
        self,
        cell_object_id: str,
        load: float,
        source_name: str,
        issued: int,
        approved: int,
    ):
        p = (
            Point("attacker_control")
            .tag("cellObjectID", cell_object_id)
            .tag("mode", self.mode)
            .tag("source", source_name)
            .field("load", load)
            .field("issued", issued)
            .field("approved", approved)
            .time(datetime.datetime.now(datetime.timezone.utc), WritePrecision.NS)
        )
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
                "Host": "service-ricxapp-xappattacker-http.ricxapp",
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
                            "ActionID": 4,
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
