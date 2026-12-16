"""Cliente do Conflict Manager (ric-plt-conflictmgr-iacm) para os xApps.

Fonte: xapp-MRO/src/cm_client.py; as cópias de MLB, ML e Focused são mantidas
idênticas por ../sync_cm_client.sh (não edite as cópias).

Dois transportes, escolhidos por CM_TRANSPORT:

``http`` (padrão, comportamento das campanhas já executadas)
    Cada decisão vai a CMF_EVALUATE_URL; as permitidas seguem num RIC Control
    Request que o próprio xApp envia ao E2 Termination (rmr_rts). Com
    CM_TLS_CERT/CM_TLS_KEY/CM_TLS_CA a chamada usa mTLS (aponte
    CMF_EVALUATE_URL para o listener https do CM, porta 8445).

``e2control``
    E2_Control_API da RICAPI R005 v03.00 (gRPC, §6.2.3.1): o xApp entrega o
    Control Header e a Control Message E2SM-RC ao CM, que avalia, envia o RIC
    Control ao E2 Node e responde Success, Reject (CONTROL_CONFLICT) ou
    Failure. O xApp não envia mais RIC Control pelo RMR.

Cada parâmetro vai num E2 CONTROL próprio: o CM avalia um pedido com vários
parâmetros de forma atômica (todos ou nenhum), e o caminho HTTP sempre
avaliou um parâmetro por vez. Um pedido por parâmetro mantém os mesmos
vereditos do caminho HTTP.
"""

import os
import threading
from dataclasses import dataclass
from typing import List, Optional, Tuple

from .asn1_defs.e2sm_kpm_rc import E2SM_KPM_RC

# ---------------------------------------------------------------------------
# Configuração (variáveis de ambiente)
# ---------------------------------------------------------------------------

TRANSPORT_HTTP = "http"
TRANSPORT_E2CONTROL = "e2control"

CM_TRANSPORT = os.environ.get("CM_TRANSPORT", TRANSPORT_HTTP).strip().lower()
CM_E2CONTROL_ADDR = os.environ.get(
    "CM_E2CONTROL_ADDR", "service-ricplt-conflictmgr-http.ricplt:50051"
)
CM_E2CONTROL_TIMEOUT_S = float(os.environ.get("CM_E2CONTROL_TIMEOUT_S", "2"))
# Prazo (ms) que o CM tem para entregar o RIC Control ao E2 Termination.
CM_E2CONTROL_TIMER_MS = int(os.environ.get("CM_E2CONTROL_TIMER_MS", "1000"))
CM_TLS_CERT = os.environ.get("CM_TLS_CERT", "")
CM_TLS_KEY = os.environ.get("CM_TLS_KEY", "")
CM_TLS_CA = os.environ.get("CM_TLS_CA", "")
# Nome esperado no certificado do CM, se o endereço não for um dos SANs.
CM_TLS_SERVER_NAME = os.environ.get("CM_TLS_SERVER_NAME", "")

RAN_FUNCTION_RC = 300

# Metadado gRPC com o nome do xApp, aceito pelo CM só nos modos off e
# permissive e sem certificado (e2control.SourceMetadata).
SOURCE_METADATA = "x-iacm-source"


def http_tls_kwargs() -> dict:
    """Argumentos de requests.post para mTLS com o CM (vazio sem TLS)."""
    kw = {}
    if CM_TLS_CERT and CM_TLS_KEY:
        kw["cert"] = (CM_TLS_CERT, CM_TLS_KEY)
    if CM_TLS_CA:
        kw["verify"] = CM_TLS_CA
    return kw


# ---------------------------------------------------------------------------
# E2SM-RC (o mesmo ASN.1 que o nori-cmf.cc decodifica)
# ---------------------------------------------------------------------------

_asn1_lock = threading.Lock()  # os objetos pycrate são globais e com estado


def encode_control_header() -> bytes:
    """E2SM-RC ControlHeader-Format1. O nori-cmf.cc não o usa no caminho de
    parâmetros: ueId/style/action são marcadores inócuos."""
    with _asn1_lock:
        hdr = E2SM_KPM_RC.E2SM_RC_ControlHeader
        hdr.set_val(
            (
                "controlHeader-Format1",
                {"ueId": b"\x00\x00", "ric-ControlStyle-Type": 1, "ric-ControlAction-ID": 1},
            )
        )
        return hdr.to_aper()


def encode_control_message(decisions: List[Tuple[int, float]]) -> bytes:
    """E2SM-RC ControlMessage-Format1 com um RANParameter-Item por decisão
    (parameter_id, value), em mili-unidades (convenção do nori-cmf.cc)."""
    items = [
        {
            "ranParameterItem-ID": param_id,
            "ranParameterItem-valueType": (
                "ranParameter-Element",
                {"keyFlag": False, "ranParameter-Value": ("valueInt", int(round(value * 1000.0)))},
            ),
        }
        for param_id, value in decisions
    ]
    with _asn1_lock:
        msg = E2SM_KPM_RC.E2SM_RC_ControlMessage
        msg.set_val(("controlMessage-Format1", {"ranParameters-List": items}))
        return msg.to_aper()


# ---------------------------------------------------------------------------
# Global E2 Node ID a partir do R-NIB
# ---------------------------------------------------------------------------


@dataclass(frozen=True)
class E2NodeId:
    """Global E2 Node ID de um gNB: PLMN (3 octetos) e gNB ID (BIT STRING)."""

    plmn: bytes
    gnb_id: bytes
    gnb_bits: int

    @property
    def gnb_value(self) -> int:
        """Valor inteiro do gNB ID: a chave gnbId de controls.cmf.e2control.nodes."""
        return int.from_bytes(self.gnb_id, "big") >> (8 * len(self.gnb_id) - self.gnb_bits)


def parse_bitstring(nb_id: str) -> Tuple[bytes, int]:
    """Converte o gNB ID do R-NIB em (octetos, bits).

    O e2mgr guarda o BIT STRING como dígitos binários (representação XER, p.ex.
    '0011000100000000000000000000'); aceita-se também hexadecimal ('31000000',
    32 bits). O gNB ID tem de 22 a 32 bits (TS 38.413)."""
    s = (nb_id or "").strip()
    if s and set(s) <= {"0", "1"} and 22 <= len(s) <= 32:
        bits = len(s)
        value = int(s, 2)
    else:
        try:
            value = int(s, 16)
        except ValueError:
            raise ValueError(f"gNB ID {nb_id!r} não é binário nem hexadecimal") from None
        bits = 4 * len(s)
        if not 22 <= bits <= 32:
            raise ValueError(f"gNB ID {nb_id!r} com {bits} bits (esperado 22 a 32)")
    nbytes = (bits + 7) // 8
    return (value << (8 * nbytes - bits)).to_bytes(nbytes, "big"), bits


def node_id_from_rnib(plmn_id: str, nb_id: str) -> E2NodeId:
    """E2NodeId a partir de NbIdentity.global_nb_id (plmn_id em hexadecimal)."""
    plmn = bytes.fromhex((plmn_id or "").strip())
    if len(plmn) != 3:
        raise ValueError(f"PLMN {plmn_id!r} deve ter 3 octetos")
    gnb, bits = parse_bitstring(nb_id)
    return E2NodeId(plmn, gnb, bits)


# ---------------------------------------------------------------------------
# E2_Control_API
# ---------------------------------------------------------------------------


@dataclass
class ControlOutcome:
    """Resultado de um E2 CONTROL: success, reject, failure ou error (sem
    resposta do CM, p.ex. indisponível ou não autorizado)."""

    kind: str
    detail: str = ""

    @property
    def applied(self) -> bool:
        return self.kind == "success"


def describe_cause(cause) -> str:
    """'application_layer=CONTROL_CONFLICT', a partir de um Cause da RICAPI."""
    parts = []
    msg = cause
    while msg is not None:
        group = msg.WhichOneof("cause_group") if msg.DESCRIPTOR.oneofs_by_name.get("cause_group") else None
        if group is None:
            break
        value = getattr(msg, group)
        field = msg.DESCRIPTOR.fields_by_name[group]
        if field.enum_type is not None:
            parts.append(f"{group}={field.enum_type.values_by_number[value].name}")
            break
        msg = value
    return ",".join(parts) or "unspecified"


class E2ControlClient:
    """Cliente gRPC da E2_Control_API do CM."""

    def __init__(
        self,
        address: str = CM_E2CONTROL_ADDR,
        source: str = "MRO",
        cert: str = CM_TLS_CERT,
        key: str = CM_TLS_KEY,
        ca: str = CM_TLS_CA,
        server_name: str = CM_TLS_SERVER_NAME,
        timeout_s: float = CM_E2CONTROL_TIMEOUT_S,
        timer_ms: int = CM_E2CONTROL_TIMER_MS,
    ):
        import grpc  # só exigido no transporte e2control

        from .ricapi import e2_control_api_pb2 as e2
        from .ricapi import e2_control_api_pb2_grpc as e2_grpc
        from .ricapi import e2_related_apis_common_ies_ver_1_2_0_pb2 as e2ies
        from .ricapi import near_rt_ric_apis_common_ies_ver_3_0_0_pb2 as common

        self._grpc, self._e2, self._e2ies, self._common = grpc, e2, e2ies, common
        self.timeout_s = timeout_s
        self.timer_ms = timer_ms
        self._transaction = 0
        self._lock = threading.Lock()
        if ca:
            with open(ca, "rb") as f:
                root = f.read()
            chain = priv = None
            if cert and key:
                with open(cert, "rb") as f:
                    chain = f.read()
                with open(key, "rb") as f:
                    priv = f.read()
            creds = grpc.ssl_channel_credentials(root_certificates=root, private_key=priv, certificate_chain=chain)
            options = [("grpc.ssl_target_name_override", server_name)] if server_name else []
            self._channel = grpc.secure_channel(address, creds, options=options)
        else:
            self._channel = grpc.insecure_channel(address)
        # Sem certificado de cliente, o CM (modos off/permissive) identifica o
        # xApp por este metadado.
        self._metadata = [] if (cert and key and ca) else [(SOURCE_METADATA, source)]
        self._stub = e2_grpc.E2_Control_APIStub(self._channel)

    def close(self):
        self._channel.close()

    def _next_transaction(self) -> int:
        with self._lock:
            self._transaction = (self._transaction + 1) % 256
            return self._transaction

    def build_request(self, node: E2NodeId, header: bytes, message: bytes, call_process_id: bytes = b""):
        e2, e2ies, common = self._e2, self._e2ies, self._common
        gnb = common.GlobalE2NodeId.GlobalE2NodeGnbId(
            global_gnb_id=common.GlobalGnbId(
                plmn_identity=common.PlmnIdentity(value=node.plmn),
                gnb_id=common.BitString(value=node.gnb_id, len=node.gnb_bits),
            )
        )
        req = e2.E2ControlRequest(
            procedure_transaction_id=common.ProcedureTransactionId(value=self._next_transaction()),
            global_e2_node_id=common.GlobalE2NodeId(gnb=gnb),
            ran_function_id=common.RanFunctionId(value=RAN_FUNCTION_RC),
            e2_control_header=e2ies.E2ControlHeader(value=header),
            e2_control_message=e2ies.E2ControlMessage(value=message),
            e2_control_timer=self.timer_ms,
        )
        # Sem E2 Control Ack Request: o RIC Control sai sem o IE, como o
        # xApp sempre enviou (o CM ainda não correlaciona o ack do E2 Node).
        if call_process_id:
            req.e2_call_process_id.value = call_process_id
        return e2.E2ControlInitMsg(e2_control_request=req)

    def control(self, node: E2NodeId, header: bytes, message: bytes) -> ControlOutcome:
        """Executa um E2 CONTROL e traduz a resposta."""
        try:
            out = self._stub.E2ControlProc(
                self.build_request(node, header, message), timeout=self.timeout_s, metadata=self._metadata
            )
        except self._grpc.RpcError as exc:
            code = exc.code().name if hasattr(exc, "code") and exc.code() else "UNKNOWN"
            details = exc.details() if hasattr(exc, "details") else str(exc)
            return ControlOutcome("error", f"{code}: {details}")
        kind = out.WhichOneof("type_of_message")
        if kind == "e2_control_success":
            return ControlOutcome("success")
        if kind == "e2_control_reject":
            return ControlOutcome("reject", describe_cause(out.e2_control_reject.cause))
        if kind == "e2_control_failure":
            return ControlOutcome("failure", describe_cause(out.e2_control_failure.cause))
        return ControlOutcome("error", "empty E2ControlOutMsg")
