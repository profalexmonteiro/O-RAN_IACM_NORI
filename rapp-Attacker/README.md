# rapp-Attacker — rApp adversarial e estudo de conflitos A1

Diretório análogo ao `xapp-Attacker/`, mas do lado do **Non-RT RIC**. Traz um rApp
que ataca pela interface **A1** (políticas no Policy Management Service), um rApp
vítima e um detector, para estudar **conflitos de política** (CMF / IACM) em
laboratório. Material **didático** — use só no seu testbed, com autorização.

Endereços deste lab: Non-RT RIC em **10.0.2.3** (PMS na porta 30094) e Near-RT RIC
(Blueprint v1) em **10.0.2.15**.

---

## 1. Afinal, um rApp é um container? Um pod?

**Sim.** Um rApp é uma aplicação **containerizada** que roda sobre o Non-RT RIC/SMO
e atua na RAN por interfaces como A1 e O1. Em tempo de execução ele é **um ou mais
containers**, ou seja, **um ou mais pods** no Kubernetes do Non-RT RIC.

O que varia é *como* o pod é empacotado e colocado no ar:

- No O-RAN SC "de verdade", o rApp é empacotado como um **CSAR** e gerido pelo
  **rApp Manager** (ACM/ONAP) — que neste cluster existe
  (`nonrtric-plt-rappmanager:0.4.1`). O ciclo é *onboard → deploy → activate*, e no
  fim o rApp Manager cria os pods via Kubernetes/Helm.
- Mas a **lógica** de um rApp (falar A1 com o PMS) não precisa do rApp Manager para
  rodar. Por isso este diretório oferece **duas formas** de executar a mesma lógica,
  da mais simples à mais "produção":

| Forma | O que é | Precisa de pod? | Precisa de build? |
|-------|---------|-----------------|-------------------|
| **A. Processo no host** | roda o `.py` direto na VM, falando com o PMS pela porta 30094 | não | não |
| **B. Pod via `kubectl`** | o código vai num **ConfigMap** e um pod o executa usando uma imagem Python já presente no cluster | **sim** | **não** |

A forma **B** é o caminho padrão aqui: entrega o rApp **como pod** sem exigir
`docker` na VM (que não está instalado) nem acesso a um registry externo.

> Uma imagem OCI própria (base de um CSAR, p.ex.) também é possível — bastaria um
> `Dockerfile` baseado numa imagem já presente no containerd — mas não é necessária:
> a forma B já roda como pod compatível no cluster.

---

## 2. Pré-requisitos

- Non-RT RIC instalado e o PMS respondendo: `curl -s localhost:30094/a1-policy/v2/rics`.
- O RIC alvo cadastrado e **AVAILABLE** (aqui, `blueprint-v1`) — veja
  `docs/conectar-near-rt-ric.md` do repositório **nonRT-RIC**.
- O **tipo de política 20** (handover) criado no RIC — passo 3 abaixo.
- Para as formas B/C: `kubectl` com o kubeconfig do Non-RT RIC
  (`~/.kube/microk8s-nonrtric.config`).

---

## 3. Passo comum — criar o tipo de política de handover

O tipo precisa existir no A1 Mediator (Blueprint) e ser sincronizado pelo PMS. Na VM
do **Blueprint** (10.0.2.15), com o A1 Mediator acessível:

```bash
A1MED=http://localhost:10000          # ajuste a porta se necessário
curl -sS -X PUT "$A1MED/a1-p/policytypes/20" \
  -H "Content-Type: application/json" \
  --data @tipo-handover.json
```

> Requer A1 Mediator **3.1.2** (formato `create_schema`). Veja
> `docs/conectar-near-rt-ric.md` do repositório **nonRT-RIC**.

Confirme, na VM do Non-RT RIC, que o PMS enxergou o tipo:

```bash
curl -sS localhost:30094/a1-policy/v2/rics | python3 -m json.tool
# blueprint-v1 deve estar AVAILABLE com "20" em policytype_ids
```

---

## 4. Forma A — rodar no host (rápido, para aula/teste)

```bash
./rapp-benigno.py --celula 5 --valor 0          # vítima: baseline estável
./rapp-malicioso.py overlap_direct --celula 5   # atacante: um dos modos (ver §7)
./detectar-conflitos-a1.py                      # mede/mostra o conflito
./rapp-malicioso.py --limpar && ./rapp-benigno.py --limpar   # limpeza
```

O padrão do PMS é `http://localhost:30094/a1-policy/v2`; mude com a variável `PMS`.

---

## 5. Forma B — rodar como pods Kubernetes

### 5.1 Manual (passo a passo)

```bash
export KUBECONFIG=~/.kube/microk8s-nonrtric.config

# (instalação) o código dos rApps vai para um ConfigMap
kubectl -n nonrtric create configmap rapp-attacker-code \
  --from-file=_rapp_comum.py --from-file=rapp-benigno.py \
  --from-file=rapp-malicioso.py --from-file=detectar-conflitos-a1.py

# (instalação) sobe os dois pods
kubectl -n nonrtric apply -f deploy/rapp-benigno.yaml
kubectl -n nonrtric apply -f deploy/rapp-malicioso.yaml

# (ativação) escolhe o modo do atacante e a célula
kubectl -n nonrtric set env deployment/rapp-malicioso MODO=overlap_direct CELULA=5

# (verificação)
kubectl -n nonrtric get pods -l estudo=conflitos-a1
```

Dentro do pod, o rApp fala com o PMS por DNS interno
(`policymanagementservice.nonrtric:8081`) e reaplica a política a cada 30 s
(variável `LOOP`), como um rApp real que mantém sua intenção no ar.

### 5.2 Automatizado (`deploy.sh`)

```bash
./deploy.sh overlap_direct 5     # instala + ativa (modo, célula)
./undeploy.sh                    # remove pods/ConfigMap e limpa as políticas
```

O `deploy.sh` confere o pré-requisito do tipo 20, publica o ConfigMap, aplica os
Deployments e os ativa. Variáveis: `KUBECONFIG`, `NS`, `RIC`, `TIPO`, `RAPP_IMAGE`.

### 5.3 Ver os conflitos gerados pelos pods

O jeito mais simples é rodar o **detector no host** (não depende de `kubectl logs`):

```bash
./detectar-conflitos-a1.py
```

Saída típica:

```
[DIRETO]   celula 5 HOMeasurementOffset: rapp-mobilidade=0.0 vs rapp-malicioso=6
[INDIRETO] celula 5, grupo de handover: ...
[IMPLICITO] celula 5: HOMeasurementOffset e TxPower ...
```

Como alternativa, o mesmo detector roda como **Job**:
`kubectl -n nonrtric apply -f deploy/rapp-detector.yaml`.

> **Nota sobre `kubectl logs`:** nesta VM o IP mudou (10.0.2.15 → 10.0.2.3) e o
> certificado do kubelet ficou para o IP antigo, então `kubectl logs` falha com erro
> de TLS. Por isso o detector no host é o caminho recomendado. Para corrigir os logs,
> regenere os certificados do MicroK8s (`sudo microk8s refresh-certs --cert server.crt`)
> e reinicie o kubelet.

---

## 6. Modos do atacante e taxonomia

| Modo | Taxonomia | Técnica |
|------|-----------|---------|
| `overlap_direct` | direto · horizontal | mesmo parâmetro e célula, valor oposto |
| `group_indirect` | indireto · horizontal | outro parâmetro do mesmo grupo de handover (TTT) |
| `stealth_implicit` | implícito · horizontal | TxPower/energia degrada o KPI de handover |
| `flap` | disponibilidade | reescreve a política alternando +6/−6 em alta frequência |
| `framing` | atribuição | usa o `service_id` da vítima, para ela levar a culpa |
| `scope_creep` | escopo | amplia o alcance para todas as células (`cellId '*'`) |

Eixos (taxonomia O-RAN): **dificuldade de detecção** (direto/indireto/implícito —
DCD/ICD/ImCD) × **camada** (horizontal = mesma camada, rApp ↔ rApp).

---

## 7. Limite importante: conflito horizontal, não vertical

As políticas ficam no armazém do PMS e são empurradas ao Near-RT RIC pela A1, mas
**nada traduz** essas políticas em ação do xApp de handover do Blueprint (os xApps do
`O-RAN_IACM_NORI` não consomem políticas A1 no modo síncrono — o
`a1_adjustment_recommended` é só alarme). O efeito **vertical / na RAN real**
dependeria de um adaptador **A1 → Conflict Manager** que ainda não existe.

Portanto, este estudo mede o conflito **no plano das políticas** (detecção), não na
vazão/handover real. É a contraparte Non-RT RIC do `xapp-Attacker`, útil para
comparar com a detecção/mitigação do IACM/CMF.

**Ética:** pesquisa e ensino em testbed próprio. Não use contra redes ou RICs de
terceiros sem autorização explícita.

---

## 8. Arquivos

```text
rapp-Attacker/
├── _rapp_comum.py            cliente REST do PMS (só biblioteca padrão)
├── rapp-benigno.py           rApp vítima (baseline estável)
├── rapp-malicioso.py         rApp atacante (6 modos)
├── detectar-conflitos-a1.py  detector simples de conflitos A1
├── tipo-handover.json        tipo de política A1 (id 20)
├── deploy.sh / undeploy.sh   automação (forma B)
└── deploy/                   manifestos Kubernetes
    ├── rapp-benigno.yaml      Deployment da vítima
    ├── rapp-malicioso.yaml    Deployment do atacante
    └── rapp-detector.yaml     Job do detector
```
