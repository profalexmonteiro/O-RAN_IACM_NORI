# Plano de conformidade com o WG3 e o WG11 da O-RAN ALLIANCE

**Projeto:** O-RAN_IACM_NORI (Conflict Manager, SDL Observer e xApps)
**Data:** 12/12/2026
**Situação:** proposta; nada deste plano foi implementado

## 1. Resumo

O projeto não atende hoje aos requisitos de segurança do WG11 para o Near-RT RIC e segue só em parte a arquitetura do WG3. Há três lacunas principais:

1. **Identidade.** O CM confia no nome que o xApp declara no campo `source`. Um xApp malicioso pode se apresentar como `MLB` e herdar suas permissões.
2. **Canal.** A consulta ao CM usa HTTP sem criptografia, autenticação ou autorização.
3. **Aplicação do veredito.** O CM só aconselha. O xApp envia o controle direto ao `e2term` e pode ignorar uma recusa.

O plano tem nove fases (0 a 8) e soma cerca de **19 a 25 semanas-pessoa** (estimativa inicial, a revisar na fase 0). As fases 0 a 2, com **6 a 8 semanas**, resolvem as três lacunas e são o mínimo recomendado para a pesquisa. As demais são necessárias para a conformidade ampla.

Parte das exigências depende de componentes da O-RAN SC (`submgr`, `e2term`, `dbaas`) ou de elementos que a bancada não tem, como SMO e PKI de operadora. Para esses casos, o plano indica o que é possível demonstrar.

## 2. Base da análise

| Documento | Uso | Situação |
|---|---|---|
| ETSI TS 104 104 V9.1.0 (2025-06), requisitos e controles de segurança (WG11) | cláusulas 5.1.3 (Near-RT RIC e xApps), 5.2.4 (E2) e 5.3.2 (pacotes) | consultado |
| O-RAN Security Protocols Specifications (WG11) | versões e cifras de TLS, IPsec e OAuth 2.0 | **falta consultar** |
| O-RAN.WG3.RICARCH e especificação das APIs do Near-RT RIC (WG3) | API de *E2 Guidance*, registro de xApps, mitigação de conflitos | **falta consultar** |
| E2SM-RC e E2SM-CCC (WG3) | modelo de serviço do controle | **falta consultar** |

Por isso, os itens do WG11 abaixo têm referência direta à norma; os do WG3 precisam ser confirmados na fase 0.

## 3. Situação atual

### 3.1 WG11

| Exigência | O que pede | Hoje | Fase |
|---|---|---|---|
| REQ-SEC-NEAR-RT-3, CTL-1 e CTL-6 | mTLS nas APIs REST entre xApp e plataforma | Não atende. HTTP no CM e no `submgr`. Só o canal SDL Observer → CM usa mTLS | 1 e 4 |
| REQ-SEC-XAPP-3 e 4, CTL-12 a 14 | xApp ID único (UUID v4), dentro do certificado do xApp | Não atende. Nome declarado em `source` | 1 |
| E2 Guidance (5.1.3.2) | só xApp autorizado recebe orientação do CM | Parcial. Há lista de escopos, mas sobre um nome não autenticado | 1 |
| E2 Control (5.1.3.2) | só xApp autorizado envia controle, em escopo definido | Não atende. O envio ao `e2term` não é verificado | 2 |
| REQ-SEC-NEAR-RT-4, CTL-3 | OAuth 2.0 (*client credentials*) nas APIs REST | Não atende | 3 |
| REQ-SEC-NEAR-RT-1 e 2 | autenticar e autorizar o acesso ao SDL | Não atende. Redis sem TLS; o Observer identifica o xApp pelo IP | 4 |
| E2 Subscription (5.1.3.2) | inscrição só para xApps e nós permitidos | Não atende. O `submgr` aceita qualquer pedido | 4 |
| CTL-2 e CTL-7 | IPsec nas APIs de tempo crítico sem TLS, como as de E2 | Não atende. RMR sem proteção | 5 |
| REQ-SEC-E2-1, CTL-E2-1 | IPsec na interface E2 | Não atende. SCTP sem proteção | 5 |
| CTL-17 | validar valores e taxa dos dados recebidos pelo E2, com registro de falhas | Parcial. O CM limita decisões e o Observer verifica a carga no SDL; os dados do E2 não são validados na entrada | 7 |
| REQ-SEC-ALM-PKG-1 a 6 | pacotes de xApp certificados, assinados e verificados | Não atende | 7 |
| REQ-SEC-SLM | registros de segurança padronizados, protegidos e centralizados | Parcial. Há `verdict_*.csv` e `signal_*.csv`, sem proteção nem formato padrão | 7 |
| CTL-4, 5 e 8 (A1); CTL-9 a 11, 15 e 16 (Y1) | segurança de A1 e Y1 | Fora do escopo: o experimento não usa essas interfaces | — |

### 3.2 WG3 (a confirmar na fase 0)

| Tema | Hoje | Fase |
|---|---|---|
| API de *E2 Guidance* | A rota `/ric/v1/conflictmgr/e2guidance` existe, mas responde sempre HTTP 400. Os xApps usam `/ric/v1/cmf/evaluate`, uma API própria | 6 |
| Registro do xApp e atribuição do xApp ID | Registro no `appmgr`, sem credencial | 1 e 6 |
| Modelo de serviço do controle | Mensagem simplificada, baseada em E2SM-RC, com numeração própria (1 = CIO, 2 = histerese, 3 = TTT) | 6 |
| Aplicação da decisão | Consultiva. O artigo de Adamczyk & Kliks redireciona os controles para o CM | 2 |

### 3.3 Outros riscos encontrados no código

- **Rotas administrativas abertas.** Qualquer pod pode chamar `PUT /ric/v1/cmf/parametergroups` e alterar os grupos usados na detecção de conflitos indiretos, ou `POST /ric/v1/cmf/results/restart`. Isso permitiria contornar a detecção ou interferir nos resultados.
- **`rmr_rts` não depende da rota 12040.** Remover essa rota dos xApps não deve impedir o envio do controle; o bloqueio precisa ser feito na rede ou no `e2term`.
- **O Flannel não aplica `NetworkPolicy`.** Criar essas políticas no cluster atual não teria efeito.

## 4. Arquitetura proposta

```mermaid
flowchart LR
    CA["CA da bancada<br/>(papel da PKI)"] -. "certificado com xApp ID" .-> X
    AS["Servidor OAuth 2.0"] -. "token" .-> X
    X["xApps"] -- "1. pedido de controle<br/>mTLS + token" --> CM["Conflict Manager<br/>identidade, escopo e conflito"]
    CM -- "2. veredito" --> X
    CM -- "3. controle aprovado<br/>RMR sobre IPsec" --> E2T["e2term<br/>inacessível aos xApps"]
    E2T -- "4. E2AP sobre IPsec" --> NS3["ns-3 (19 células)"]
    X -- "mTLS" --> GW["SDL Observer<br/>como gateway do SDL"] --> DB["dbaas"]
    X -- "mTLS + token" --> SUB["submgr<br/>(atrás de proxy)"]
```

Decisões principais:

- **A identidade vem do certificado.** O CM lê o xApp ID do certificado e localiza nele o nome e o escopo. Se `source` for diferente, recusa com HTTP 403 e registra o evento.
- **O CM envia o controle aprovado.** A rede impede os xApps de falar direto com o `e2term`. Assim, ignorar o veredito deixa de funcionar.
- **O SDL Observer vira ponto obrigatório de acesso ao SDL**, para todos os xApps.
- **O modo atual é mantido.** Uma opção `--security off|wg11` no `run_experiment.sh` preserva a comparação com os resultados já obtidos.

## 5. Plano de implementação

### Fase 0: normas, linha de base e decisões (1 a 2 semanas)

- Obter RICARCH, APIs do Near-RT RIC, E2SM-RC, E2SM-CCC e Security Protocols; confirmar as seções 3.2 e 4.
- Criar uma marca (*tag*) no Git e arquivar os resultados da campanha atual.
- Medir a latência de `/evaluate` e a taxa de decisões, para comparar depois.
- **Testes de viabilidade:** (a) com a porta 38000 bloqueada, confirmar que o `rmr_rts` não usa outra conexão; (b) confirmar que o CM consegue enviar o tipo 12040 pela rota `meid`.

**Pronto quando:** a matriz da seção 3 estiver confirmada com o número da cláusula, e o teste de viabilidade tiver resultado.

### Fase 1: mTLS e identidade do xApp (2 semanas)

| Onde | Modificação |
|---|---|
| `deploy/pki.sh` (novo) | CA da bancada e um certificado por instância de xApp, com `urn:uuid:<xApp ID>` no SAN; renovação e revogação. Reaproveita a lógica de `sdl-observer/deploy/deploy.sh` |
| `procedures/xapp_tls.go` (novo, no CM) | servidor mTLS só com as rotas dos xApps, no padrão de `evidence_tls.go` |
| `procedures/handlers.go` | `handleControl` obtém o ator do certificado e recusa `source` divergente |
| `config/config.go` e `cmf/intentaware.go` | registro `xApp ID → nome, escopo`, no lugar da lista fixa de `defaultIntentScopes` |
| `main/main.go` | separa as rotas em três grupos: xApps, instrumentação do ns-3 e administração; a porta 8080 deixa de aceitar decisões |
| `helm/conflictmgr/` | segredo, porta e parâmetros do novo servidor |
| `xapp-*/src/custom_xapp.py` | `_filter_through_cmf` com certificado e sessão HTTPS persistente, para não refazer o *handshake* a cada decisão |
| charts dos xApps e `run_experiment.sh` | montagem dos certificados e opção `--security` |

**Pronto quando:** pedidos sem certificado, com certificado de outra CA, vencido ou com `source` falso forem recusados; e MRO, MLB, ML e Focused completarem uma rodada curta sem `CMF verdict unavailable`.

### Fase 2: veredito obrigatório (3 a 4 semanas)

| Onde | Modificação |
|---|---|
| `procedures/` e `main/main.go` (CM) | rota que recebe a decisão e o controle codificado, avalia e, se aprovar, envia o tipo 12040 por RMR; o CM confere se o conteúdo codificado corresponde à decisão avaliada |
| `helm/conflictmgr/templates/configmap.yaml` e `rtmgr` | rota 12040 do CM para os nós E2 |
| rede do cluster | instala um componente que aplique `NetworkPolicy` e bloqueia o acesso do namespace `ricxapp` à porta 38000 do `e2term` (ver seção 6.2) |
| `xapp-*/src/custom_xapp.py` | substitui `rmr_rts` pelo envio ao CM |

O modo `cycleOnly` já existente, com aplicação por um gateway mTLS, é uma alternativa. Ele decide por ciclos, o que muda o comportamento do experimento; por isso não é a primeira opção.

**Alternativa, se o bloqueio de rede não bastar:** alterar o `e2term` para aceitar o tipo 12040 só do CM. Exige manter um fork da O-RAN SC.

**Limite:** o bloqueio se baseia no endereço de rede do pod. A autenticação criptográfica da origem só vem com o IPsec, na fase 5.

**Pronto quando:** um xApp que ignore a recusa e envie o controle direto não alterar nenhum parâmetro no ns-3.

### Fase 3: OAuth 2.0 (2 semanas)

- Instalar um servidor de autorização com *client credentials*, autenticação do cliente por certificado e token vinculado ao certificado. O Keycloak é candidato; confirmar o consumo de memória na VM.
- Definir escopos, por exemplo `cm.guidance`, `e2.control:HOHysteresis`, `e2.subscribe` e `sdl.read:kpimon`.
- No CM, validar assinatura, emissor, destinatário, validade e escopo do token.
- Nos xApps, obter e renovar o token fora do laço de decisão.

**Pronto quando:** token ausente, vencido, de outro xApp ou sem escopo for recusado.

### Fase 4: SDL e APIs da plataforma (3 semanas)

- **SDL:** evoluir o `sdl-observer/` para gateway com mTLS e permissões de leitura e escrita por xApp; trocar `SDL_ACTOR_MAP` (por IP) pela identidade do certificado. O Redis do `dbaas` (6.2.14) já oferece TLS e permissões por usuário (ACL), hoje desativados. A biblioteca `ricsdl` dos xApps não tem opção de TLS nem de senha; prever um proxy local no pod.
- **`submgr`, `appmgr` e `e2mgr`:** colocar um proxy com mTLS e validação de token à frente das APIs REST, sem alterar o código da O-RAN SC. No `submgr`, limitar xApps e nós E2.
- **Rede:** ampliar as regras da fase 2 para bloquear o acesso direto ao `dbaas` e às APIs.

**Pronto quando:** um xApp não conseguir acessar o `dbaas` ou o `submgr` sem passar pelos proxies, nem escrever em dados de outro xApp.

### Fase 5: IPsec no RMR e no E2 (2 a 3 semanas)

- strongSwan com IKEv2 e certificados da mesma CA, nos pods que trocam RMR e entre o ns-3 (no host) e o `e2term`.
- Todos os pods estão em um único nó. A criptografia de CNI entre nós não protegeria esse tráfego; é preciso proteger pod a pod.
- Medir o impacto no SCTP e no tempo real do ns-3.

**Pronto quando:** uma captura de pacotes mostrar só ESP nesses trechos, as 19 células completarem o E2 setup e a conexão sem IPsec for recusada.

### Fase 6: alinhamento com o WG3 (3 a 4 semanas)

- Implementar a API de *E2 Guidance* conforme a norma; manter `/evaluate` só no modo legado.
- Integrar o registro do xApp à emissão do xApp ID e do certificado.
- Escolher o modelo de serviço adequado a CIO, histerese e TTT, entre E2SM-RC e E2SM-CCC, e usar seus identificadores. Afeta `nori-cmf.cc`, as definições ASN.1 e todos os xApps.

**Pronto quando:** as mensagens forem validadas contra os esquemas e o ASN.1 oficiais.

### Fase 7: pacotes, registros e validação de entrada (2 a 3 semanas)

- Assinar imagens e charts, gerar a lista de componentes (SBOM), analisar vulnerabilidades e verificar a assinatura na instalação.
- Executar os contêineres sem root e com o mínimo de privilégios.
- Registrar eventos de segurança em formato estruturado, com data ISO 8601 e fuso, IP e xApp ID; enviar a um repositório central com proteção contra alteração.
- Validar faixa e taxa dos dados do E2 antes do uso.

**Pronto quando:** um pacote alterado não puder ser instalado e cada recusa das fases 1 a 5 gerar um registro.

### Fase 8: validação experimental (1 a 2 semanas, mais o tempo de máquina)

A matriz completa leva de 22 a 28 h por configuração. Novos cenários:

| Cenário | Pergunta |
|---|---|
| atacante autorizado (xApp comprometido) | o CM detecta o comportamento, e não só a ausência na lista? |
| falsificação de identidade (`source=MLB`) | a fase 1 impede? |
| atacante que ignora o veredito | a fase 2 impede? |
| sem segurança × com segurança | qual é o custo em latência, CPU e indicadores de rede? |

## 6. Viabilidade na bancada atual

Levantamento feito em 12/12/2026, só com consultas, no cluster em uso.

### 6.1 O que existe

| Item | Situação |
|---|---|
| Kubernetes | 1.16.0, um nó; RBAC ativo; *admission webhooks* v1 disponíveis; PodSecurityPolicy não aplicada |
| Helm | 3.5.4; chart próprio do CM; xApps instalados pelo `dms_cli` |
| Recursos | 5 CPUs, 15 GiB de RAM (9,8 GiB disponíveis), 189 GB livres em disco |
| Rede | Flannel (VXLAN), sem suporte a `NetworkPolicy`; `bridge-nf-call-iptables=1` |
| Kernel | 5.4, com módulos de IPsec (`esp4`, `xfrm`) e SCTP |
| `dbaas` | Redis 6.2.14 compilado com TLS; hoje sem TLS nem senha |
| `rtmgr` | 0.9.6, com API para acrescentar rotas (`addrmrroute`) |
| Kong | 1.4 sem banco de dados; não serve para mTLS e OAuth 2.0 nessa configuração |
| xApps | contêineres executados como root, com a conta de serviço `default`; o chart não monta segredos |

### 6.2 Achado sobre o envio do controle

Durante uma rodada, cada xApp que teve decisões aprovadas mantinha uma conexão **própria** com a porta 38000 do `e2term`, separada daquela em que recebe as medições. O `Attacker`, cujas decisões são todas recusadas, não tinha essa conexão. Portanto, o controle parece sair por ela, e bloqueá-la na rede pode tornar o veredito obrigatório **sem modificar o `e2term`**. Falta o teste (a) da fase 0.

### 6.3 O que dá para implementar

| Fase | Viável hoje? | Como, com contêineres, charts e Kubernetes |
|---|---|---|
| 1. mTLS e identidade | **Sim** | `Secret` por xApp; novo servidor no chart do CM, no padrão de `evidenceTLS`; `kubectl patch` após o `dms_cli install`, ou alteração do modelo `xapp-std`, para montar o certificado |
| 2. Veredito obrigatório | **Sim, após teste** | rota do CM no `rtmgr`; RMR dinâmico no chart do CM; componente de `NetworkPolicy` compatível com o Flannel |
| 3. OAuth 2.0 | **Sim** | servidor de autorização como `Deployment`; validação do token no CM |
| 4. SDL e APIs | **Sim, com adaptações** | TLS e ACL do Redis; contêineres auxiliares (*sidecars*) nos pods do `submgr`, `appmgr` e `e2mgr` |
| 5. IPsec | **Possível, risco alto** | strongSwan como *sidecar* com `NET_ADMIN` e também no host; pode afetar o tempo real do ns-3 |
| 6. WG3 | **Parcial** | depende das normas e de código (CM, xApps e ns-3), não do Kubernetes |
| 7. Pacotes e registros | **Parcial** | assinatura no registry local e verificação no script; contêineres sem root; sem SMO, a verificação de pacotes é simulada |

A CA do Kubernetes **não** deve emitir os certificados dos xApps: o servidor da API aceita certificados dessa CA como credencial de acesso ao cluster. Use uma CA própria da bancada.

## 7. Cronograma e prioridade

| Fase | Semanas-pessoa | Depende de | Prioridade |
|---|---|---|---|
| 0. Normas e linha de base | 1–2 | — | essencial |
| 1. mTLS e identidade | 2 | 0 | essencial |
| 2. Veredito obrigatório | 3–4 | 1 | essencial |
| 3. OAuth 2.0 | 2 | 1 | conformidade |
| 4. SDL e APIs da plataforma | 3 | 1 e 3 | conformidade |
| 5. IPsec | 2–3 | 1 | conformidade |
| 6. Alinhamento com o WG3 | 3–4 | 0 e 1 | conformidade |
| 7. Pacotes e registros | 2–3 | 1 | conformidade |
| 8. Validação | 1–2 | fases adotadas | essencial |

As fases 0 a 2 e a 8 formam um recorte completo para a pesquisa, com **7 a 10 semanas-pessoa**.

## 8. Riscos

| Risco | Resposta |
|---|---|
| A criptografia atrasa as decisões e muda os resultados | sessões persistentes; comparar com a linha de base da fase 0 |
| Os congelamentos da VM distorcem as medições | resolver no hospedeiro antes da fase 8; conferir pausas em `verdict_*.csv` |
| Kubernetes 1.16 sem suporte e incompatível com ferramentas atuais | verificar versões na fase 0; avaliar uma bancada nova |
| Trocar o CNI interrompe a RIC | cópia da VM e teste em ambiente separado |
| O bloqueio de rede não impede o `rmr_rts` | teste (a) da fase 0; se falhar, fork pequeno e isolado do `e2term` |
| O cenário de *reonboarding* muda de sentido, pois cada identidade passa a exigir certificado | relatar separadamente os modos `off` e `wg11` |
| MRO e MLB são iguais nos projetos CMF e IACM | aplicar a mudança nos dois, com `--security off` como padrão |

## 9. O que a bancada não permite afirmar

- **Certificação.** Cumprir o plano permite dizer que os controles foram implementados e testados. Conformidade oficial exige os testes e processos da O-RAN ALLIANCE.
- **PKI de operadora e SMO.** A CA e a verificação de pacotes serão simuladas.
- **A1 e Y1.** Continuam fora do escopo.

## 10. Decisões necessárias

1. **Escopo:** recorte essencial (fases 0, 1, 2 e 8) ou plano completo? *Recomendação: começar pelo essencial e reavaliar depois da fase 2.*
2. **Rede:** é aceitável instalar um componente de `NetworkPolicy` no cluster? Sem ele, ou sem um fork do `e2term`, o veredito continua consultivo.
3. **Bancada:** manter o Kubernetes 1.16 ou migrar? *Recomendação: manter; nenhuma fase exige a migração, que só facilitaria o uso de ferramentas atuais.*
4. **Normas:** quem obterá os documentos do WG3 e do WG11 que faltam?

## Referências

- [ETSI TS 104 104 V9.1.0](https://www.etsi.org/deliver/etsi_TS/104100_104199/104104/09.01.00_60/ts_104104v090100p.pdf)
- [Adamczyk e Kliks, Conflict Mitigation Framework and Conflict Detection in O-RAN Near-RT RIC](https://arxiv.org/pdf/2305.07117)
- [O-RAN SC, tabelas de rotas do RMR](https://docs.o-ran-sc.org/projects/o-ran-sc-ric-plt-lib-rmr/en/latest/rt_tables.html)
- [O-RAN ALLIANCE, WG3](https://www.o-ran.org/technical-groups/wg3)
