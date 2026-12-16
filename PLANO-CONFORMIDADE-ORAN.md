# Plano de implementação: conformidade do IACM com as especificações O-RAN

Objetivo: levar o `ric-plt-conflictmgr-iacm` (IACM) à **conformidade** com os
requisitos aplicáveis das TS e ao **alinhamento** com as soluções dos TR em
[`spec/`](spec/).

| Documento | Tipo | Como é usado aqui |
|---|---|---|
| WG3 RICARCH R005 v09.00 | TS | conformidade: arquitetura e procedimentos E2 |
| WG3 RICAPI R005 v03.00 | TS | conformidade: mensagens e protocolo das APIs E2 |
| WG11 SRCS R005 v16.00 | TS | conformidade: requisitos e controles de segurança |
| WG3 ConMit R004 v01.00 | TR (informativo) | alinhamento: conceitos e soluções de mitigação |
| WG11 xApps Security R005 v07.00 | TR (informativo) | alinhamento: KI#3 e Sol#11 |

Um TR não cria requisito, portanto não se declara "conformidade" com ConMit ou
xApps Security. (O prefácio do ConMit diz "Technical Specification", mas o
título e o §1 o definem como relatório técnico.)

O que a RICAPI define, e o que deixa em aberto, para o IACM:

| API | Situação na RICAPI v03.00 |
|---|---|
| E2 Control | completa: procedimento §6.2.3, mensagens §6.3.2.15 a .18 e `.proto` §6.3.4.2.2.3 |
| E2 Guidance | só nomes: listada em §6.1.2, com as mensagens §6.3.2.19 a .21 vazias e sem `.proto` |
| E2 Conflict Mitigation Support | ausente |

Estimativas em tamanho (P/M/G), não em dias.

---

## 1. Linha de base

| Requisito ou solução | Referência | Estado | Evidência no código |
|---|---|---|---|
| CM como função de plataforma | RICARCH §6.2.3 | atende | chart `conflictmgr`, destinado ao `ricplt` |
| Conflitos diretos, indiretos e implícitos | ConMit §4.2.1 | alinhado | `cmf/cdagent.go`, `cmf/pmon.go` |
| Detecção pré-ação | ConMit §5.1.1 (KI#1) | alinhado para controles de handover | `cmf/intentaware.go`, `cmf/cycle.go` |
| Detecção direta E2SM pela plataforma | ConMit §5.2.2 (Sol#2) | parcial: três parâmetros, sem Global E2 Node ID e RAN Function ID | `detect`, `cmf/cdagent.go` |
| Detecção pós-ação por KPI | ConMit §5.2.4 (Sol#4) | parcial: KPIs fixos, não informados pelos xApps | `cmf/pmon.go` |
| Dependências configuradas pelo operador | ConMit §5.2.5 a §5.2.7 (Sol#5 a #7) | **lacuna**: ver WP6 | `cmf/framework.go` |
| Resolução por prioridade | ConMit §6.1.1 e §6.2.1.1 | alinhado: priorização é uma opção citada | `cmf/cragent.go` |

Ressalvas:

- A solução proposta em ConMit §6.2.1 é o **valor comum** (média ou Nash), que o
  IACM não implementa. A prioridade aparece ali só como alternativa.
- ConMit §5.2.3 (Sol#3) é detecção feita **pelos xApps** e não se aplica ao IACM.
- O CM é **consultivo**: os xApps consultam `/evaluate` e enviam o RIC Control
  por conta própria, via RMR (tipo 12040). Um xApp que ignora o veredito não é
  barrado. Na RICAPI, quem avalia o conflito e envia o controle é a plataforma: ver WP7.

---

## 2. Lacunas a fechar

| Lacuna | Referência | Estado atual | WP |
|---|---|---|---|
| E2 Control API com avaliação de conflito na plataforma | RICAPI §6.2.3.1 | ausente; o xApp envia o controle direto | WP7 |
| gRPC com Protocol Buffers nas APIs E2 | RICAPI §6.1.1, §6.3.4.2 | ausente; só REST | WP7 |
| mTLS e TLS nas APIs | SRCS SEC-CTL-NEAR-RT-1, -6 | só nos listeners `evidence` e `cycle`; o resto é HTTP | WP1 |
| Autorização por xApp | SRCS SEC-CTL-NEAR-RT-3A, -3B, -3C | ausente; `source` é autodeclarado | WP1 |
| OAuth 2.0 | SRCS SEC-CTL-NEAR-RT-3 | ausente | WP1 |
| Identidade do xApp no certificado | SRCS SEC-CTL-NEAR-RT-12 a -14 | ausente | WP1 |
| Validação de valor e taxa, com log de falha | SRCS SEC-CTL-NEAR-RT-18 | parcial | WP1 |
| `ParameterGroups` sem efeito na detecção | ConMit §5.2.5 | tabela gravada, nunca consultada | WP6 |
| E2 Guidance e Guidance Modification | RICARCH §6A.2.3.4, §9.3.3.1, §9.3.3.5 | a rota só devolve HTTP 400 | WP2 |
| Guidance obrigatória na subscrição | xApps Security Sol#11 | ausente | WP2 |
| E2 Conflict Mitigation Support | RICARCH §6A.3.3.1, §9.3.3.6 | ausente | WP3 |
| Logs, métricas, tracing e O1 | RICARCH §6.2.6.2; SRCS REQ-SEC-SLM-* | parcial | WP4 |

---

## WP0: Arnês de conformidade (P), pré-requisito

- Criar `conformance/` com um teste por linha das tabelas §1 e §2, marcado com o
  ID da referência (ex.: `SRCS-SEC-CTL-NEAR-RT-3C`, `RICARCH-9.3.3.1`).
- Separar no relatório **conformidade (TS)** e **alinhamento (TR)**.
- `conformance/run.sh` sobe o CM e exercita cada item pela API.
- Definir onde os testes rodam: `go test ./...` já faz parte do `Dockerfile`, mas
  a VM atual não tem `go` nem `docker` no PATH.
- **Aceite:** matriz gerada automaticamente, com as lacunas da §2 em vermelho.

## WP1: Segurança das APIs (G)

1. **Listener TLS para a API principal.** Hoje o `xapp-frame` a serve em HTTP.
   Reaproveitar a configuração TLS 1.3 de `procedures/evidence_tls.go`, mas com
   `VerifyClientCertIfGiven` e checagem no handler. O `RequireAndVerifyClientCert`
   derruba o handshake, o que impede responder 403 e auditar a negação.
2. **Cobrir todas as rotas:** `/control`, `/evaluate`, `/pmdata`,
   `/parametergroups`, `/conflicts`, `/tables/*`, `/results*` e
   `/ric/v1/conflictmgr/e2guidance`.
3. **Identidade:** xApp ID como UUIDv4 (também RICAPI §10.1.2) em `urn:uuid:` no subjectAltName. Manter um
   mapa UUID → nome do ator (`MRO`, `MLB`, ...), e rejeitar mensagem cujo `source`
   não corresponda ao certificado.
4. **Autorização:** mapa `xApp ID → {operações, células, parâmetros}` em
   `controls.cmf.security.authz`, consultado antes de cada decisão.
5. **OAuth 2.0** com Client Credentials Grant sobre mTLS. O SRCS exige o suporte;
   se ficar fora do testbed, registrar como não conformidade conhecida.
6. **Entrada e logs:** validar faixa e taxa por xApp; registrar como evento de
   segurança as falhas de validação e as negações.
7. **Migração dos clientes**, controlada por `controls.cmf.security.mode`:
   - `off`: comportamento atual, para reproduzir os resultados já obtidos;
   - `permissive`: HTTP e TLS em paralelo, com log de quem ainda usa HTTP;
   - `enforce`: só TLS autenticado.

   Clientes: os cinco `xapp-*`, o `nori-cmf` (`--cmUrl` só aceita `http://`) e os
   scripts que leem a API. Só passar a `enforce` com todos migrados: MRO, MLB, ML
   e Focused são *fail-closed*, e o Attacker é *fail-open*. Cortar o HTTP antes
   bloquearia os legítimos e liberaria o atacante.

- **Aceite:** em `enforce`, requisição sem certificado, com `source` divergente ou
  fora do escopo recebe 403 e gera log; em `off`, os testes atuais passam sem mudança.

## WP6: Detecção guiada por `ParameterGroups` (M), antes do WP2

A detecção indireta usa uma lista fixa (`HOMeasurementOffset`, `HOHysteresis`,
`HOTimeToTrigger`) e um nome de grupo fixo. Alterar `ParameterGroups` por PUT ou
pela configuração não muda nenhuma decisão.

1. Fazer `detect` derivar os conflitos indiretos dos grupos configurados.
2. Aceitar os demais parâmetros dos grupos (`TxPower`, `ElectricalTilt`), hoje
   recusados por `evaluateIntentControl`, ou declarar o recorte de handover.
3. Proteger com flag: a mudança pode alterar vereditos e resultados experimentais.

- **Aceite:** alterar um grupo muda a detecção; com os três parâmetros atuais e os
  grupos padrão, os vereditos são idênticos aos de hoje.

## WP7: E2 Control API com imposição do veredito (G), antes do WP2

A RICAPI §6.2.3.1.2 determina que a plataforma, ao receber E2 CONTROL (Request),
avalie se deve rejeitá-lo por conflito, quando a configuração exigir, e só então
inicie o RIC Control no E2 Node. É a base normativa para tornar o CM incontornável.

1. Implementar o serviço gRPC `E2_Control_API` com o `.proto` da §6.3.4.2.2.3 e os
   IEs comuns da §6.3.4.2.3 e §10.2.1, sobre o mTLS do WP1.
2. Decodificar header e message E2SM-RC e convertê-los em `ControlMessage`. Um
   pedido pode levar vários parâmetros, e o motor avalia um por vez: definir a
   avaliação como atômica, rejeitando o pedido inteiro se um parâmetro conflitar.
3. Veredito negativo: E2 CONTROL (Reject) com a causa `Control conflict`
   (§6.3.3.4a). Positivo: enviar o RIC Control ao E2 Termination e devolver
   Success, ou Failure se o E2 Node falhar.
4. **Fechar o caminho direto.** Os xApps respondem ao E2 Termination com `rmr_rts`,
   que usa o caminho de retorno da mensagem recebida; mudar só a tabela de rotas
   pode não bastar. Avaliar, com teste, um filtro de origem no E2 Termination ou
   NetworkPolicy junto com a entrega das indicações por outro componente.
5. Migrar os cinco xApps. Manter o modo consultivo por flag, para comparação.

- **Aceite:** `RICAPI-6.2.3.1` passa nos casos Success, Reject e Failure; com a
  imposição ligada, um RIC Control enviado direto pelo `xapp-Attacker` não chega
  ao E2 Node.

## WP2: E2 Guidance (G)

A RICARCH define o fluxo, mas a RICAPI deixa as mensagens vazias. Os campos e o
`.proto` serão **proprietários**: usar um pacote próprio (ex.: `iacm.e2_guidance.v0`),
fora do namespace `ricapi`, e reaproveitar os IEs comuns da RICAPI. A conformidade
alegável aqui é de procedimento (RICARCH), não de mensagem.

1. **Request/Response (§9.3.3.1):** substituir `procedures/e2guidance.go`. A
   resposta indica se a ação proposta conflita e, se sim, como alterá-la. A
   avaliação não pode ter efeito colateral: `evaluateIntentControl` grava proposta,
   evidência e decisão, então é preciso extrair dela uma consulta somente leitura.
2. **Modification (§9.3.3.5):** notificar xApps quando a orientação anterior mudar.
   Exige que cada xApp exponha um endpoint ou assine um canal de notificação.
3. **Obrigatoriedade na subscrição (Sol#11):** a guidance é opcional hoje, e o CM
   não participa da subscrição E2. Uma flag só no CM não a impõe; escolher entre:
   - alterar o Subscription Manager para consultar o CM (imposição na subscrição);
   - exigir dos xApps do testbed (convenção, que um xApp malicioso ignora).

A recomendação de faixa segura se apoia na RICARCH §9.3.3.1. A solução de ConMit
§7.2.1 é outra, a negociação entre xApps, tratada no WP3.

Para os xApps do testbed, que agem por RIC Control, a contenção vem do WP7. Mudar o
Subscription Manager só se justifica para cobrir também subscrições POLICY.

- **Aceite:** `RICARCH-9.3.3.1` e `RICARCH-9.3.3.5` passam; seguir a recomendação
  resulta em veredito permitido, com o estado inalterado entre as duas chamadas;
  pedir guidance não altera as tabelas do CM.

## WP3: E2 Conflict Mitigation Support (G)

Nestas operações a **plataforma é o consumidor** e os xApps respondem. Não basta
renomear `/control` e `/evaluate`: o CM passa a ser cliente dos xApps. O serviço está
na RICARCH, mas não na RICAPI, então as mensagens também serão proprietárias.

1. **Processing e Information (§9.3.3.6.1):** pedir processamento a um xApp
   auxiliar, ou KPIs e preferências aos xApps em conflito. O uso é decisão da
   implementação, e só vale para xApps que declarem suporte.
2. **Avoidance Negotiation (§9.3.3.6.2; ConMit §7.2.1):** começar pela negociação
   indireta, com o CM como relay, limite de M rodadas e registro do acordo.
3. `docs/mapeamento-ricarch.md`: operação → serviço/handler → campos, separando o
   que vem da RICAPI do que é proprietário. Usar gRPC, o protocolo da RICAPI para
   as APIs E2; o REST atual fica como interface de operação e de experimento.
4. Acrescentar Global E2 Node ID e RAN Function ID a `ControlMessage`, opcionais no
   REST para não quebrar os clientes. Action Type só se aplica a subscrições.

- **Aceite:** `RICARCH-9.3.3.6.1` e `RICARCH-9.3.3.6.2` passam com xApps de teste,
  incluindo o esgotamento das M rodadas; mapeamento revisado.

## WP4: Gestão e observabilidade (M)

1. Métricas, tracing e logs do pipeline de detecção, monitoramento e resolução.
2. Fault supervision e provisioning por O1: a RICARCH §6.2.6.2 usa *shall* para a
   plataforma Near-RT RIC. Verificar o que o O1 mediator da plataforma já cobre e
   registrar o restante como não conformidade conhecida.
3. Logs de segurança conforme REQ-SEC-SLM-*: persistência, acesso e rotação.

- **Aceite:** checklist com "atende", "não atende" ou "não se aplica" por controle.

## WP5: Extensão de pesquisa, motivação A1/O1 (G), fora da conformidade

ConMit §4.3 não cobre as motivações das ações dos xApps (políticas A1,
configuração O1) e as deixa para trabalho futuro. Para fechar o circuito com o
`rapp-Attacker`:

- traduzir políticas A1 em `A1Envelope` (`cmf/cycle.go`), hoje carregado da
  configuração, ou criar um xApp que assine a política e consulte o CM;
- apresentar o resultado como extensão de pesquisa.

---

## 3. Ordem sugerida

```
WP0 ──► WP1 ──► WP6 ──► WP7 ──► WP2 ──► WP3 ──► WP4
                                                 └► WP5 (opcional)
```

WP0 dá a régua. WP1 cobre os requisitos de segurança das TS e a identidade de que
a guidance autorizada depende. WP6 corrige a base usada
pelos seguintes. WP7 torna o veredito obrigatório e tem mensagens normatizadas, por
isso vem antes de WP2 e WP3, que dependem de mensagens proprietárias. WP3 ainda exige novas
interfaces nos xApps e por isso vem depois.

## 4. Definição de pronto

- **Conformidade (TS):** verde em RICARCH §6.2.3, §6A.2.3.4, §6A.3.3.1 e §9.3.3,
  em RICAPI §6.2.3 e nos controles SRCS aplicáveis. Todo item não atendido fica listado como não
  conformidade conhecida; justificativa não o torna conforme.
- **Alinhamento (TR):** cada solução de ConMit e a Sol#11 marcadas como adotada,
  parcial ou não adotada, com o motivo.
- O modo `off` e as flags do WP6 reproduzem os vereditos anteriores.

## 5. Riscos

- **Comparabilidade:** TLS acrescenta latência ao laço de controle, e WP6 pode
  mudar vereditos. Não misturar execuções de antes e depois na mesma campanha.
- **Cenário de ataque:** o Attacker interpreta 403 como recusa, mas falha de conexão
  como permissão. Ele também usa `/tables`, que o WP1 passa a proteger. Reavaliar
  o modelo de ameaça antes de comparar resultados.
- **PKI:** WP1 exige emitir, distribuir e renovar certificados no testbed.
- **Imposição:** até o WP7, o CM continua contornável. O item 4 do WP7 é o de maior
  incerteza técnica: fazer uma prova de conceito antes de migrar os xApps.
- **Latência:** com o WP7, todo controle passa pelo CM. Medir contra o ciclo do xApp.
- **Evolução da RICAPI:** uma versão futura pode definir as mensagens de Guidance e
  exigir a troca do `.proto` proprietário.

---

## 6. Situação da implementação (16/12/2026)

Código no submódulo `ric-plt-conflictmgr-iacm`; detalhes, configuração e
limitações em `ric-plt-conflictmgr-iacm/docs/conformidade/README.md`; matriz
gerada em `ric-plt-conflictmgr-iacm/docs/conformidade/MATRIZ.md`
(`IACM_CLUSTER_CHECK=1 conformance/run.sh`): 22 itens de TS atendem com teste
aprovado e 7 ficam como não conformidade conhecida.

| WP | Situação | Pendências |
|---|---|---|
| WP0 | feito: `conformance/` (catálogo TS/TR, testes pela API com mTLS e gRPC, `run.sh`, gerador da matriz) | rodar no CI; a VM não tem Go no PATH |
| WP1 | feito: modos off/permissive/enforce, TLS 1.3 com `VerifyClientCertIfGiven`, xApp ID em `urn:uuid`, autorização por operação/célula/parâmetro/E2 Node, vínculo `source` ↔ certificado, OAuth 2.0 com token ligado ao certificado, faixa e taxa, eventos de segurança | PKI pronta; MRO, MLB, ML e Focused migrados (`CM_TRANSPORT`, `run_experiment.sh --cm-transport`); `nori-cmf` (`--cmTls*`, exige `libssl-dev`) e `run_experiment.sh` (`--cm-pki`) com mTLS; `enforce` validado no cluster (`deploy/pki/values-enforce.yaml`) |
| WP6 | feito, atrás de `controls.cmf.groupDetection` | — |
| WP7 | feito: `E2_Control_API` gRPC com o `.proto` da RICAPI, E2SM-RC/E2AP APER validados contra o pycrate dos xApps, avaliação atômica, Reject `CONTROL_CONFLICT`, Failure com revogação, envio RMR 12040; com `awaitAck`, Success só depois do RIC Control Acknowledge do E2 Node (casado pelo RICrequestID; rotas exatas no rtmgr; e2sim corrigido por `patches/e2sim`); ciclo verificado com o ns-3 (16/12); caminho direto fechado pelo `iacm-e2term-guard` (verificado no cluster) | campanha com o Attacker medindo o bloqueio do caminho direto; o Acknowledge do e2sim não diz se o ns-3 aplicou o controle |
| WP2 | feito: Guidance sem efeito colateral, com recomendação; Guidance Modification por callback | obrigatoriedade na subscrição (Sol#11) não implementada: exige alterar o submgr |
| WP3 | feito: registro de suporte, Information/Processing, negociação indireta com M ofertas, acordo registrado, `docs/conformidade/mapeamento-ricarch.md` | negociação direta; o motor ainda não consulta os acordos |
| WP4 | parcial: métricas Prometheus, log de segurança persistido com rotação por tamanho e em intervalos regulares, retenção configurável e registro das mudanças da rotação (SLM-TESS-10/-11/-12) | O1 (FM/provisionamento), envio central de logs |
| WP5 | não iniciado (opcional) | — |

A configuração padrão reproduz os vereditos anteriores: `cmf.TestVerdictsMatchGolden`
compara 1500 passos com um *golden* gerado pelo código anterior às mudanças.
