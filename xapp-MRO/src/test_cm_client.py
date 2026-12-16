"""Testes do cliente do CM (cm_client.py).

    python3 -m unittest src.test_cm_client          # a partir de xapp-MRO/

Os testes de integração sobem o servidor de bancada da E2_Control_API
(ric-plt-conflictmgr-iacm/conformance/cmd/e2control-stub) e só rodam com:

    IACM_E2CONTROL_STUB=<binário do e2control-stub>
    IACM_PKI=<saída de ric-plt-conflictmgr-iacm/deploy/pki/gen-pki.sh MRO MLB>
"""

import json
import os
import socket
import subprocess
import time
import unittest

from .asn1_defs.e2ap_2_3 import E2AP_PDU_Descriptions
from .asn1_defs.e2sm_kpm_rc import E2SM_KPM_RC
from .cm_client import (
    E2ControlClient,
    encode_control_header,
    encode_control_message,
    node_id_from_rnib,
    parse_bitstring,
)

# gNB ID que o e2sim do ns-3 gera para a célula "1": os bytes ASCII "1\0\0\0"
# em 28 bits (encode_e2apv1.cpp: size 4, bits_unused 4).
GNB1_BITS = "0011" "0001" "0000" "0000" "0000" "0000" "0000"
GNB1_VALUE = 0x3100000


class BitStringTest(unittest.TestCase):
    def test_binary_digits(self):
        self.assertEqual(parse_bitstring(GNB1_BITS), (b"\x31\x00\x00\x00", 28))

    def test_hex(self):
        self.assertEqual(parse_bitstring("B5C67788"), (b"\xb5\xc6\x77\x88", 32))

    def test_node_value_is_config_key(self):
        node = node_id_from_rnib("13F184", GNB1_BITS)
        self.assertEqual(node.plmn, b"\x13\xf1\x84")
        self.assertEqual(node.gnb_value, GNB1_VALUE)

    def test_rejects_garbage(self):
        for bad in ("", "xyz", "0101", "1" * 33):
            with self.assertRaises(ValueError, msg=bad):
                parse_bitstring(bad)
        with self.assertRaises(ValueError):
            node_id_from_rnib("13F1", GNB1_BITS)


class EncodingTest(unittest.TestCase):
    def test_message_round_trip_in_milli_units(self):
        msg = E2SM_KPM_RC.E2SM_RC_ControlMessage
        msg.from_aper(encode_control_message([(2, 3.5), (3, 0.128)]))
        items = msg.get_val()[1]["ranParameters-List"]
        got = [(i["ranParameterItem-ID"], i["ranParameterItem-valueType"][1]["ranParameter-Value"][1]) for i in items]
        self.assertEqual(got, [(2, 3500), (3, 128)])

    def test_header_is_format1(self):
        hdr = E2SM_KPM_RC.E2SM_RC_ControlHeader
        hdr.from_aper(encode_control_header())
        self.assertEqual(hdr.get_val()[0], "controlHeader-Format1")


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


STUB = os.environ.get("IACM_E2CONTROL_STUB", "")
PKI = os.environ.get("IACM_PKI", "")


@unittest.skipUnless(STUB and PKI, "defina IACM_E2CONTROL_STUB e IACM_PKI")
class E2ControlIntegrationTest(unittest.TestCase):
    """Cliente Python contra o e2control.Server real, em modo enforce."""

    @classmethod
    def _xapp(cls, name):
        d = os.path.join(PKI, "xapps", name)
        with open(os.path.join(d, "xapp-id")) as f:
            xid = f.read().strip()
        return xid, os.path.join(d, f"{name}.crt"), os.path.join(d, f"{name}.key")

    @classmethod
    def _start(cls, mode, args):
        port = _free_port()
        proc = subprocess.Popen(
            [STUB, "-listen", f"127.0.0.1:{port}", "-mode", mode, f"-node={GNB1_VALUE}=1=gnb_1"] + args,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
                return proc, f"localhost:{port}"
            except OSError:
                time.sleep(0.05)
        proc.kill()
        raise RuntimeError(proc.stderr.read())

    @classmethod
    def setUpClass(cls):
        cls.mro = cls._xapp("MRO")
        cls.mlb = cls._xapp("MLB")
        server = os.path.join(PKI, "server")
        cls.proc, cls.addr = cls._start("enforce", [
            "-cert", os.path.join(server, "conflictmgr.crt"),
            "-key", os.path.join(server, "conflictmgr.key"),
            "-ca", os.path.join(server, "client-ca.crt"),
            f"-grant={cls.mro[0]}=MRO", f"-grant={cls.mlb[0]}=MLB",
        ])
        cls.ca = os.path.join(PKI, "ca.crt")
        cls.node = node_id_from_rnib("13F184", GNB1_BITS)

    @classmethod
    def tearDownClass(cls):
        cls.proc.kill()
        cls.proc.wait()

    def client(self, who, with_cert=True):
        _, crt, key = who
        if with_cert:
            return E2ControlClient(self.addr, source="ignored", cert=crt, key=key, ca=self.ca)
        return E2ControlClient(self.addr, source="MRO", cert="", key="", ca=self.ca)

    def forwarded(self):
        return json.loads(self.proc.stdout.readline())

    def test_success_forwards_ric_control_and_conflict_is_rejected(self):
        header = encode_control_header()
        message = encode_control_message([(2, 2.0)])
        out = self.client(self.mro).control(self.node, header, message)
        self.assertEqual(out.kind, "success", out.detail)

        sent = self.forwarded()
        self.assertEqual((sent["ranName"], sent["cell"]), ("gnb_1", "1"))
        pdu = E2AP_PDU_Descriptions.E2AP_PDU
        pdu.from_aper(bytes.fromhex(sent["pdu"]))
        ies = {ie["id"]: ie["value"][1] for ie in pdu.get_val()[1]["value"][1]["protocolIEs"]}
        self.assertEqual(ies[5], 300)  # RANfunctionID
        self.assertEqual(ies[22], header)  # RICcontrolHeader, intacto
        self.assertEqual(ies[23], message)  # RICcontrolMessage, intacto
        self.assertNotIn(21, ies)  # sem RICcontrolAckRequest, como o xApp enviava

        # MLB (menor prioridade) tenta outra histerese na mesma célula:
        # conflito direto, E2 CONTROL (Reject) CONTROL_CONFLICT, e nada é
        # enviado ao E2 Node.
        out = self.client(self.mlb).control(self.node, header, encode_control_message([(2, 4.0)]))
        self.assertEqual(out.kind, "reject", out.detail)
        self.assertIn("application_layer=CONTROL_CONFLICT", out.detail)

    def test_without_certificate_is_refused_in_enforce(self):
        out = self.client(self.mro, with_cert=False).control(
            self.node, encode_control_header(), encode_control_message([(3, 0.1)]))
        self.assertEqual(out.kind, "error")
        self.assertTrue(out.detail.startswith("UNAUTHENTICATED"), out.detail)

    def test_unknown_e2_node_is_rejected(self):
        other = node_id_from_rnib("13F184", "0011" "0010" + "0" * 20)  # célula "2", não configurada
        out = self.client(self.mro).control(other, encode_control_header(), encode_control_message([(3, 0.1)]))
        self.assertEqual(out.kind, "reject")
        self.assertIn("GLOBAL_E2_NODE_ID_INVALID", out.detail)


@unittest.skipUnless(STUB, "defina IACM_E2CONTROL_STUB")
class E2ControlOffModeTest(unittest.TestCase):
    """Modo off (padrão do testbed): sem TLS, identidade pelo metadado."""

    def test_metadata_source_without_tls(self):
        proc, addr = E2ControlIntegrationTest._start("off", [])
        try:
            node = node_id_from_rnib("13F184", GNB1_BITS)
            out = E2ControlClient(addr, source="MRO", cert="", key="", ca="").control(
                node, encode_control_header(), encode_control_message([(3, 0.16)]))
            self.assertEqual(out.kind, "success", out.detail)
            self.assertEqual(json.loads(proc.stdout.readline())["ranName"], "gnb_1")
        finally:
            proc.kill()
            proc.wait()


if __name__ == "__main__":
    unittest.main()
