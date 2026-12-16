# Patch do e2sim: resposta ao RIC CONTROL REQUEST

`0001-ric-control-ack-aper.patch` corrige a resposta do e2sim
(`~/e2sim`, commit `77fec8c`) ao RIC CONTROL REQUEST. O ns-3 (`contrib/nori`)
liga o e2sim de forma estática, a partir de `/usr/local/lib/libe2sim.a`.

| | Antes | Depois |
|---|---|---|
| Codificação | XER: o e2term rejeita ("Error 2 Decoding (unpack) E2AP PDU from RAN") | APER |
| RICrequestID, RANfunctionID | zeros | ecoados do pedido |
| RICcontrolOutcome | vazio e com o ID de IE errado (24, RICcontrolStatus) | omitido (opcional) |
| RAN Function do callback | fixa em 300 | a do pedido |
| RAN Function inexistente | Acknowledge | RIC CONTROL FAILURE, causa `ricRequest: ran-function-id-invalid` |
| Ack Request = `noAck` | Acknowledge | sem resposta |
| Ack Request = `ack` ou ausente | Acknowledge inválido | Acknowledge |

Também corrige `get_function_id_from_control_request`, que percorria o vetor de
IEs de forma errada.

O Acknowledge significa que o E2 Node recebeu o pedido e o entregou à RAN
Function. O callback do ns-3 não informa se o controle foi aplicado.

Todos os xApps (IACM e CMF_NORI) e o CM usam a RAN Function 300, a mesma que o
ns-3 registra. Para eles, a busca pela RAN Function do pedido não muda nada.

## Verificação

A bancada liga o `libe2sim.a` com patch, decodifica o pedido, chama
`e2ap_handle_RICControlRequest` com um socketpair no lugar do SCTP e decodifica
a resposta com o pycrate, o mesmo codec dos xApps. Pedidos de entrada:

- gerados pelo pycrate:
  - ack → Acknowledge;
  - sem o IE → Acknowledge;
  - noAck → nenhuma resposta;
  - função 999 → Failure `ran-function-id-invalid`;
- gerados pelo `e2codec` do CM, com IE ausente, ack ou noAck: Acknowledge,
  Acknowledge e nenhuma resposta, com o RICrequestID 4242/99 ecoado.

## Instalação

```bash
patches/e2sim/install.sh           # compila numa cópia, instala o .deb (sudo) e religa o ns-3
patches/e2sim/install.sh --revert  # reinstala ~/e2sim/e2sim/build/e2sim-dev_1.0.0_amd64.deb
```

A fonte em `~/e2sim` não é alterada. **Isto afeta também o O-RAN_CMF_NORI**,
que usa o mesmo `libe2sim.a` e o mesmo `~/ns-3-dev`. Para os xApps dele, que
enviam RIC Control direto, a diferença é que o e2term deixa de registrar erro
de decodificação. As respostas aos RIC Control do CM do IACM vão ao CM por
rotas exatas (ver `ric-plt-conflictmgr-iacm/docs/conformidade/README.md`). As
respostas aos demais vão pelas rotas que o rtmgr gera para o xApp que declara
RIC_CONTROL_REQ, e os xApps do testbed as descartam.
