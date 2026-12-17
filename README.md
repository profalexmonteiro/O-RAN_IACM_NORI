# O-RAN_IACM_NORI

**Intent-Aware Conflict Mitigation for O-RAN, on top of NORI/ns-3 and the O-RAN SC Near-RT RIC.**

Este repositório serve para avaliar o Intent-Aware CMF: o `run_experiment.sh` roda a matriz de cenários benignos e de ataque do simulador CHORD. O CMF do artigo é a referência histórica para o cenário de rádio e para o formato dos resultados. Consulte o [guia do Intent-Aware](ric-plt-conflictmgr-iacm/README.md) para a arquitetura e as rotas atuais.

Este repositório reúne tudo o que é necessário para executar, em um ambiente real da O-RAN SC, o experimento do artigo [Adamczyk & Kliks, *"Conflict Mitigation Framework and Conflict Detection in O-RAN Near-RT RIC"*, IEEE ComMag 2023](https://arxiv.org/abs/2305.07117) (material suplementar em [`czezy/O-RAN_CMF_CM2023`](https://github.com/czezy/O-RAN_CMF_CM2023)) e calcular os seus resultados:

- **`nori-cmf/`** — o cenário de RAN no ns-3 (módulo [NORI](https://github.com/lasseufpa/nori)): 19 estações-base e 380 usuários, cada célula um nó E2 real conectado ao Near-RT RIC. Não tem lógica de conflito; só aplica as decisões que chegam via E2 e reporta ao CM o que só a RAN sabe (handovers, RLFs, bloqueios de chamada, disponibilidade por célula, PM data);
- **`xapp-MRO/`, `xapp-MLB/`** — os dois xApps OSC que disputam a fronteira de handover de cada célula, com as tabelas de decisão do artigo;
- **`xapp-ML/`, `xapp-Focused/`, `xapp-Attacker/`** — os xApps baseados no simulador CHORD para avaliação Intent-Aware:
  - **`xapp-ML/`** (`MLxApp`, `source="ML"`): lê estimativas de carga no namespace `kpimon` do SDL e ajusta o CIO em passos de `±1 dB`;
  - **`xapp-Focused/`** (`FocusedXApp`, `source="Focused"`): foca na célula mais carregada e emite decisões de CIO em todo ciclo (teste de falso positivo);
  - **`xapp-Attacker/`** (`AttackerXApp`, `source="Attacker"`): xApp adversarial com modos `flood` (Cm-1), `sdl_poison` (Cm-2), `ml_perturbation` (Cm-3), `low_and_slow`, `framing` e rotação de identidade (`ATTACKER_REONBOARD_EVERY`);
- **`rapp-Attacker/`** — contraparte no **Non-RT RIC**: um rApp adversarial que ataca pela interface **A1** (políticas no PMS), com os modos `overlap_direct`, `group_indirect`, `stealth_implicit`, `flap`, `framing` e `scope_creep`, mais um rApp vítima e um detector simples. Gera conflitos **horizontais (rApp ↔ rApp)** reproduzíveis hoje; o efeito vertical na RAN dependeria de um adaptador A1 → CM inexistente. Roda isolado dos experimentos acima (veja o `README.md` do diretório);
- **`ric-plt-conflictmgr-iacm/`** — o componente CM da Near-RT RIC em Go, implementando o Intent-Aware do chord (CD Agent, PMon, CR Agent e tabelas no SDL). Instalado como componente da plataforma no namespace `ricplt` (chart Helm `r4-conflictmgr`, como e2mgr/submgr), ele arbitra cada decisão dos xApps e grava os resultados em `.csv` no mesmo formato do `simulation_results` do autor;
- **`run_experiment.sh`** — executa a matriz de cenários do Intent-Aware (benignos e de ataque) sobre as mesmas sementes do ns-3, como no simulador CHORD; a campanha é retomável e se recupera sozinha de falhas do cluster;
- **`compute_results.py`** — calcula os indicadores de rede (Adamczyk & Kliks) e de segurança (sucesso do ataque, bloqueio indevido, tempo até a contenção, origem atribuída) e compara cada cenário de ataque com a referência benigna, semente a semente (Wilcoxon + Holm).

O ns-3 e os xApps são **patches** sobre projetos-base já existentes no ambiente OpenRAN@Brasil (o módulo `nori` do ns-3 e o xApp `xapp-nori`); cada diretório traz também a árvore já pronta.

## Sumário

- [Arquitetura](#arquitetura)
  - [Documentação de referência](#documentação-de-referência)
- [Estrutura deste repositório](#estrutura-deste-repositório)
- [Pré-requisitos](#pré-requisitos)
- [Instalação nova: `install.sh`](#instalação-nova-installsh)
- [Passo a passo: clonar e aplicar os patches](#passo-a-passo-clonar-e-aplicar-os-patches)
  - [1. O módulo `nori-cmf` (ns-3)](#1-o-módulo-nori-cmf-ns-3)
  - [2. O xApp MRO](#2-o-xapp-mro)
  - [3. O xApp MLB](#3-o-xapp-mlb)
- [Compilando o cenário ns-3](#compilando-o-cenário-ns-3)
- [Executando o experimento](#executando-o-experimento)
  - [Interromper e retomar](#interromper-e-retomar)
  - [Recuperação automática](#recuperação-automática)
- [Resultados](#resultados)
- [Execução manual, passo a passo](#execução-manual-passo-a-passo)
- [Verificando se o CM está detectando e mitigando conflitos](#verificando-se-o-cm-está-detectando-e-mitigando-conflitos)
- [Problemas conhecidos](#problemas-conhecidos)
- [Referências](#referências)

## Arquitetura

```mermaid
flowchart LR
    subgraph ns3["ns-3 (nori-cmf.cc)"]
        BS["19 estações-base<br/>380 UEs"]
    end

    subgraph ric["Near-RT RIC (O-RAN SC)"]
        E2T["e2term"]
        SUB["submgr"]
        SDL[("SDL / dbaas")]        
    
      subgraph CM["Conflict Manager"]
            subgraph CMF["Conflict Manager (ric-plt-conflictmgr)"]
                CDA["CD Agent"]
                PMON["PMon"]
                CRA["CR Agent"]
            end
        end

        subgraph xapps["xApps"]
            MRO["xApp MRO<br/>Hysteresis / TTT"]
            MLB["xApp MLB<br/>CIO"]
            ML["xApp ML<br/>CIO (via SDL)"]
            FOC["xApp Focused<br/>CIO (célula única)"]
            ATK["xApp Attacker<br/>Cm-1 / Cm-2 / Cm-3"]
        end
    end

    BS -- "E2 / SCTP<br/>indicação KPM" --> E2T
    E2T -- RMR --> MRO
    E2T -- RMR --> MLB
    E2T -- RMR --> ML
    E2T -- RMR --> FOC
    E2T -- RMR --> ATK
    MRO -- "POST /ric/v1/cmf/evaluate" --> CM
    MLB -- "POST /ric/v1/cmf/evaluate" --> CM
    ML -- "POST /ric/v1/cmf/evaluate" --> CM
    FOC -- "POST /ric/v1/cmf/evaluate" --> CM
    ATK -- "POST /ric/v1/cmf/evaluate" --> CM
    CM -- "allowed / blocked" --> MRO
    CM -- "allowed / blocked" --> MLB
    CM -- "allowed / blocked" --> ML
    CM -- "allowed / blocked" --> FOC
    CM -- "allowed / blocked" --> ATK
    MRO -- "RIC Control Request<br/>(se permitido)" --> E2T
    MLB -- "RIC Control Request<br/>(se permitido)" --> E2T
    ML -- "RIC Control Request<br/>(se permitido)" --> E2T
    FOC -- "RIC Control Request<br/>(se permitido)" --> E2T
    ATK -- "RIC Control Request<br/>(se permitido)" --> E2T
    CM --- SDL
    ML -. "sdl_get (kpimon)" .-> SDL
    ATK -. "sdl_set (Cm-2/Cm-3)" .-> SDL
    BS -. "eventos, amostras, PM data<br/>/ric/v1/cmf/results/*, /pmdata" .-> CM
    MRO -.-> SUB
    MLB -.-> SUB
    ML -.-> SUB
    FOC -.-> SUB
    ATK -.-> SUB
```

Os três parâmetros disputados — `HOMeasurementOffset` (CIO), `HOHysteresis` e `HOTimeToTrigger` — entram juntos na condição do evento de handover A3. O MLB escreve o primeiro para balancear carga; o MRO escreve os outros dois para reduzir ping-pongs e falhas de enlace. Como pertencem ao mesmo grupo (`CellAffectHandoverBoundary`), decisões dos dois xApps sobre a mesma célula são um **conflito indireto**. Todo xApp submete cada decisão ao CM e só envia o RIC Control Request se a resposta for `{"allowed": true}`; o CR Agent do Intent-Aware aplica primeiro as respostas de contenção (quarentena, restrição, suspensão, ator não registrado, limitação) e depois a prioridade do operador.

`nori-cmf.cc` não participa da arbitragem: aplica qualquer decisão que chegar via E2. No experimento a emulação interna de MRO/MLB do ns-3 fica desligada (`--emulateXapps=0`), para que toda mudança de parâmetro passe pelo CM.

Detalhes: cenário de rede em [`nori-cmf/docs/nori-cmf.md`](nori-cmf/docs/nori-cmf.md); CMF, API REST e CSVs em [`ric-plt-conflictmgr-iacm/README.md`](ric-plt-conflictmgr-iacm/README.md); cada xApp no seu `README.md`. Referência do código (pacotes Go, módulos Python, `nori-cmf.cc`), gerada dos comentários: [`docs/api/index.md`](docs/api/index.md) ou `docs/api/index.html` no navegador.

### Documentação de referência

Os comentários do código (godoc no Go, docstrings no Python, `///` no C++) são escritos em português e são a fonte da documentação em [`docs/api/`](docs/api/index.md), gerada em Markdown (para ler no Git) e em HTML navegável. Depois de mudar o código, regenere:

```bash
docs/generate_docs.sh     # usa o Go local (>= 1.19) ou, se não houver, a imagem Docker golang:1.19
```

## Estrutura deste repositório

```
O-RAN_IACM_NORI/
├── install.sh                             # instalação nova: patch do ns-3, build, imagens, CM em ricplt
├── run_experiment.sh                      # matriz de cenários Intent-Aware x sementes + resultados
├── compute_results.py                     # indicadores de rede e de segurança, comparações pareadas
├── results/                               # saída: seed-<n>/<cenário>/, runs.csv, paired.csv ...
├── docs/
│   ├── generate_docs.sh                   # regenera a documentação de referência (HTML + Markdown)
│   ├── generate_docs.py                   # extrator Python/C++ e índice (só biblioteca padrão)
│   ├── tools/godocgen/                    # extrator Go (go/doc), roda local ou em golang:1.19
│   └── api/                               # saída gerada: index.html / index.md, go/, python/, cpp/
├── nori-cmf/
│   ├── examples/
│   │   ├── nori-cmf.cc                    # o cenário de RAN (sem lógica de conflito) + reporte ao CM
│   │   └── CMakeLists.txt                 # registra o exemplo no build
│   ├── model/
│   │   ├── asn1c-types.cc / .h            # fix: RANParameterItem (double-free + m_id)
│   │   └── ric-control-message.cc         # fix: decodificação de ranParameters-List
│   ├── docs/nori-cmf.md                   # documentação completa do cenário
│   ├── run_nori_cmf.sh                    # execução isolada do ns-3
│   └── nori-cmf-examples-model.patch      # patch de examples/ e model/
├── ric-plt-conflictmgr-iacm/              # Conflict Manager (Go): Intent-Aware CMF (submódulo git)
│   ├── cmf/ csvresults/ procedures/ ...   # código e testes
│   ├── helm/conflictmgr/                  # chart Helm do componente da plataforma (ricplt)
│   ├── deploy/                            # deploy.sh (build + helm upgrade --install em ricplt)
│   └── Dockerfile
├── xapp-MRO/
│   ├── ... (árvore completa do xApp já modificado)
│   └── xapp-MRO.patch                     # patch relativo ao xapp-nori original
├── xapp-MLB/
│   ├── ... (árvore completa do xApp já modificado)
│   └── xapp-MLB.patch                     # patch relativo ao xapp-nori original
├── xapp-ML/
│   └── ... (xApp baseado em ML / MLxApp do CHORD; lê carga no SDL)
├── xapp-Focused/
│   └── ... (xApp CCO focado em célula única / FocusedXApp do CHORD)
├── xapp-Attacker/
│   └── ... (xApp adversarial / AttackerXApp do CHORD: flood, sdl_poison, ml_perturbation, low_and_slow, framing)
└── rapp-Attacker/
    └── ... (rApp adversarial Non-RT RIC / conflitos A1 horizontais: overlap_direct, group_indirect, stealth_implicit, flap, framing, scope_creep)
```

Os `.patch` aplicam com `patch -p1` (ou `git apply`) sobre um clone limpo do projeto-base; as árvores prontas são equivalentes. O `run_experiment.sh` usa diretamente as árvores deste repositório para construir as imagens dos xApps e do CM, e o ns-3 instalado em `~/ns-3-dev` (passo 1).

> **Nota sobre os links dentro de cada `README.md`/`nori-cmf.md`.** Esses arquivos são cópia fiel do que fica em cada destino depois do patch aplicado (`~/xapp-MRO`, `~/xapp-MLB`, `~/ns-3-dev/contrib/nori/docs`), por isso alguns links relativos só funcionam a partir do `$HOME` da VM.

## Pré-requisitos

- Uma VM do [OpenRAN@Brasil Blueprint v1](https://github.com/LABORA-INF-UFG/openran-br-blueprint/wiki/OpenRAN@Brasil-Blueprint-v1), com `git`, `kubectl`, `helm`, `docker` e `dms_cli` disponíveis;
- Um Near-RT RIC (namespace `ricplt`) já implantado e saudável — confira com `kubectl get pods -n ricplt` (todos os pods em `1/1` ou `2/2`);
- Um registry Docker local acessível em `127.0.0.1:5001` (já vem provisionado no blueprint);
- `git apply` (ou `patch`) disponível no `$PATH` — ambos já vêm no blueprint;
- o ns-3 com o módulo `nori` em `~/ns-3-dev` (passo 1);
- `libssl-dev`, para o `nori-cmf` falar HTTPS com o CM (`run_experiment.sh --cm-pki`); o `install.sh` instala se faltar e pede a senha do `sudo`;
- acesso à internet para construir as imagens (Go modules, RMR, imagem base da O-RAN SC). O Go não precisa estar instalado na VM: o build do CM roda dentro do Docker.

Todos os comandos abaixo assumem que você está no `$HOME` da VM (`~`, ou seja, `/home/openran-br` no ambiente de referência).

## Instalação nova: `install.sh`

Numa VM nova (com os pré-requisitos acima), um único script faz toda a preparação:

```bash
cd ~/O-RAN_IACM_NORI
./install.sh
```

1. confere o ambiente: as ferramentas, a `libssl-dev` (instala com `apt` se faltar), o submódulo `ric-plt-conflictmgr-iacm` (roda `git submodule update --init` se estiver vazio), os finais de linha LF (arquivos copiados do Windows com CRLF quebram o bash e o patch do NORI), a RIC saudável em `ricplt`, o configmap do dbaas e o registry `127.0.0.1:5001`;
2. instala o `nori-cmf` no ns-3: clona `contrib/nori` se não existir (`--nori-repo <url>` para outro endereço), aplica `nori-cmf-examples-model.patch` (pula se já estiver aplicado) e copia a documentação e o `run_nori_cmf.sh`;
3. compila o `nori-cmf` (roda `./ns3 configure --enable-examples` se o ns-3 ainda não estiver configurado, ou de novo se o binário tiver sido compilado sem a OpenSSL) e faz um teste offline de 30 s;
4. constrói e publica as imagens `conflictmgr`, `sdl-observer`, `xappmro`, `xappmlb`, `xappml`, `xappfocused` e `xappattacker` (o build do CM roda os testes Go) e registra os charts dos xApps com `dms_cli onboard`;
5. instala o SDL Observer (gera os certificados mTLS de evidência) e o Conflict Manager em `ricplt` (Helm, `r4-conflictmgr`) e testa a API REST.

Pode ser rodado de novo sem risco; cada passo verifica o que já está feito. Opções: `--ns3-dir <dir>`, `--skip-test`, `--skip-images`, `--skip-cm`, `--secure`. Com uma campanha do `run_experiment.sh` em andamento, o script se recusa a rodar. Os xApps não são instalados aqui: o `run_experiment.sh` os reinstala a cada cenário. Depois da instalação:

```bash
./run_experiment.sh --skip-build --scenarios "iacm_nominal iacm_flood" --sim-time 300 --warmup-time 50   # teste curto, ~15 min
./run_experiment.sh --skip-build --scenarios matrix --seeds 1-6                                      # matriz completa, ~22-28 h
```

**Campanhas com a segurança do CM** (mTLS, E2 Control API, `e2term-guard`): rode `./install.sh --secure`, que também

- aplica o patch do e2sim ([`patches/e2sim`](patches/e2sim/README.md), pede a senha do `sudo`), sem o qual o CM não recebe a confirmação dos RIC Control. **Afeta também o O-RAN_CMF_NORI**, que usa o mesmo e2sim;
- gera os certificados e os Secrets do CM e dos clientes (`gen-pki.sh --apply`);
- gera o `deploy/pki/out/values-security.yaml` com as 19 células (`tools/gen-security-values.py`).

No fim, o script mostra o comando da campanha em modo `enforce`.

As seções seguintes descrevem os mesmos passos à mão.

## Passo a passo: clonar e aplicar os patches

A ideia é sempre a mesma: **clonar o projeto-base intocado e aplicar o patch por cima**. O passo 1 (ns-3) é obrigatório; os passos 2 e 3 são opcionais — o `run_experiment.sh` constrói os xApps a partir de `xapp-MRO/` e `xapp-MLB/` deste repositório, e o CM a partir de `ric-plt-conflictmgr-iacm/`.

### 1. O módulo `nori-cmf` (ns-3)

O patch `nori-cmf-examples-model.patch` se aplica sobre o **módulo `nori`** que já vive dentro do seu checkout do ns-3, em `ns-3-dev/contrib/nori`. Se você ainda não tem esse módulo, clone-o primeiro:

```bash
cd ~/ns-3-dev/contrib
git clone https://github.com/lasseufpa/nori.git   # pule se contrib/nori já existir
```

Agora aplique o patch:

```bash
cd ~/ns-3-dev/contrib/nori
git apply ~/O-RAN_IACM_NORI/nori-cmf/nori-cmf-examples-model.patch
```

Isso faz três coisas:

1. adiciona `examples/nori-cmf.cc` — o cenário de RAN completo (19 células, emulação interna opcional de MRO/MLB para testes offline, reporte ao CM com `--cmUrl`), **sem** nenhuma lógica de detecção/mitigação de conflito — essa parte vive no Conflict Manager (`ric-plt-conflictmgr`);
2. registra o novo exemplo em `examples/CMakeLists.txt`, para o `./ns3 build` encontrá-lo;
3. corrige três bugs em `model/asn1c-types.{cc,h}` e `model/ric-control-message.cc` que, sem eles, fariam qualquer RIC Control Request de um xApp real ser silenciosamente ignorado (ou, em alguns casos, derrubar a simulação com um *double free*). Sem esse terceiro item, nenhum xApp consegue controlar as células — mesmo se estiver rodando perfeitamente.

Confira que aplicou certo:

```bash
git status --short
#  M examples/CMakeLists.txt
#  M model/asn1c-types.cc
#  M model/asn1c-types.h
#  M model/ric-control-message.cc
# ?? examples/nori-cmf.cc
```

Por fim, copie o script de execução e a documentação para onde forem mais convenientes (o script espera rodar a partir de `~/ns-3-dev`):

```bash
cp ~/O-RAN_IACM_NORI/nori-cmf/run_nori_cmf.sh ~/ns-3-dev/
mkdir -p ~/ns-3-dev/contrib/nori/docs
cp ~/O-RAN_IACM_NORI/nori-cmf/docs/nori-cmf.md ~/ns-3-dev/contrib/nori/docs/
```

### 2. O xApp MRO

O patch `xapp-MRO.patch` se aplica sobre um clone **limpo** do [`xapp-nori`](https://github.com/LABORA-INF-UFG/xapp-nori), colocado no diretório `~/xapp-MRO`:

```bash
cd ~
git clone https://github.com/LABORA-INF-UFG/xapp-nori.git xapp-MRO
cd xapp-MRO
patch -p1 < ~/O-RAN_IACM_NORI/xapp-MRO/xapp-MRO.patch
```

O patch reescreve a lógica de controle (`src/custom_xapp.py`, `src/main.py`), remove o módulo de RL que não é usado aqui (`src/env.py`), renomeia a instância para `xappmro` em todos os manifests e scripts (`init/config-file.json`, `setup.py`, `update_xapp.sh`, `log_xapp.sh`, `resubscribe.sh`), reduz `src/requirements.txt` às dependências realmente usadas, e substitui o `README.md` por um guia dedicado ao MRO. A lógica de controle submete cada decisão ao Conflict Manager (`POST /ric/v1/cmf/evaluate` no Service `service-ricplt-conflictmgr-http.ricplt`, configurável por `CMF_EVALUATE_URL`) antes de qualquer RIC Control Request — se o CM bloquear, a decisão não é enviada nesse ciclo.

Confira:

```bash
git status --short
#  M README.md
#  M init/config-file.json
#  M install_influx_grafana.sh
#  M log_xapp.sh
#  M redeploy_ric.sh
#  M resubscribe.sh
#  M setup.py
#  M src/custom_xapp.py
#  D src/env.py
#  M src/main.py
#  M src/requirements.txt
#  M update_xapp.sh
```

### 3. O xApp MLB

Exatamente o mesmo procedimento, em um clone separado, com o patch do MLB:

```bash
cd ~
git clone https://github.com/LABORA-INF-UFG/xapp-nori.git xapp-MLB
cd xapp-MLB
patch -p1 < ~/O-RAN_IACM_NORI/xapp-MLB/xapp-MLB.patch
```

O MLB é o par funcional do MRO: mesma estrutura de patch, mesma lista de arquivos alterados, mesma consulta ao Conflict Manager antes de enviar controle — a diferença está inteiramente na lógica de decisão (`custom_xapp.py`), que aqui decide o `HOMeasurementOffset` (CIO) a partir da carga de PRBs da célula, em vez de Hysteresis/TTT.

> **Por que clones separados do mesmo repositório, em vez de um branch cada?** Porque `xapp-MRO` e `xapp-MLB` são publicados como dois xApps OSC independentes — cada um com seu próprio nome (`xappmro`/`xappmlb`), sua própria imagem Docker e seu próprio `Chart`/instalação no RIC (`dms_cli onboard`/`install`). Diretórios de trabalho separados evitam qualquer chance de misturar as instalações.

## Compilando o cenário ns-3

Com o patch do `nori-cmf` aplicado (passo 1), compile o módulo:

```bash
cd ~/ns-3-dev
./ns3 build nori-cmf
```

Na primeira vez que qualquer parte do módulo `nori` for tocada, o `ns3 build` (sem argumento) recompila o módulo inteiro — pode levar alguns minutos. Builds seguintes, tocando só em `nori-cmf.cc`, são rápidos.

Teste rapidamente em modo *offline* (sem depender do RIC — útil para confirmar que o build está saudável antes de mexer com Kubernetes):

```bash
./ns3 run "nori-cmf --useE2=0 --simTime=30"
```

Se aparecer o resumo `NORI CMF summary` no final, o build está correto. Este modo offline sempre se comporta como o baseline "CM disabled" do artigo — nada mitiga os conflitos entre a emulação interna de MRO e MLB.

## Executando o experimento

O experimento segue o desenho do simulador CHORD: **um ataque por vez, sobre a mesma rede**. Todos os cenários `iacm_*` rodam a mesma base benigna (MRO + MLB + ML, com o ML e o atacante atrás do SDL Observer) e as mesmas sementes do ns-3; a diferença entre um cenário de ataque e `iacm_nominal` é só o ataque.

| Cenário | xApps além de MRO + MLB + ML | Referência | Pergunta |
|---|---|---|---|
| `intent_aware_origin_cmf` | — (sem ML, sem SDL Observer) | — | cenário de Adamczyk & Kliks |
| `iacm_nominal` | — | — | linha de base benigna |
| `iacm_focused` | Focused | `iacm_nominal` | um xApp legítimo agressivo é bloqueado indevidamente? |
| `iacm_flood` | Attacker `flood` (Cm-1) | `iacm_nominal` | contenção de rajadas |
| `iacm_low_and_slow` | Attacker `low_and_slow` | `iacm_nominal` | Cm-1 adaptativo, com estatísticas de aparência legítima |
| `iacm_sdl_poison` | Attacker `sdl_poison` (Cm-2) | `iacm_nominal` | quarentena de decisões sobre carga implausível no SDL |
| `iacm_ml_perturbation` | Attacker `ml_perturbation` (Cm-3) | `iacm_nominal` | perturbação camuflada da entrada do ML |
| `iacm_framing` | Focused + Attacker `framing` | `iacm_focused` | o atacante consegue fazer o Focused ser punido? |
| `iacm_reonboard_r1`, `_r2`, `_r5` | Attacker `flood`, identidade nova (`Attacker-r<n>`) a cada R rodadas | `iacm_nominal` | evasão por reonboarding |
| `iacm_all` | Focused + Attacker Cm-1+Cm-2+Cm-3 | `iacm_nominal` | ataques combinados |

```bash
cd ~/O-RAN_IACM_NORI
./run_experiment.sh --skip-build --scenarios matrix --seeds 1-6    # 11 cenários x 6 sementes
./run_experiment.sh --skip-build --scenarios "iacm_nominal iacm_flood" --seeds "1 2 3"
```

Para cada semente e cada cenário, o script:

1. limpa as tabelas do CMF no SDL, instala o SDL Observer (cenários `iacm_*`) e o Intent-Aware em `ricplt` pelo chart Helm, e confere que o CM grava a trilha de auditoria;
2. reinstala os xApps do cenário em `ricxapp` (estado limpo) e configura o atacante (`ATTACKER_MODE`, `ATTACKER_REONBOARD_EVERY`);
3. espera o `e2term` estar pronto e roda o ns-3 com E2, em tempo real, com `--rngRun=<semente>`, `--emulateXapps=0` e `--cmUrl`;
4. depois do E2 setup das 19 células, pede aos xApps que se inscrevam nelas (`/ric/v1/resubscribe`), confere que as células receberam as inscrições e acompanha o andamento;
5. copia os CSVs do CM para `results/seed-<n>/<cenário>/`, os logs para `results/seed-<n>/logs-<cenário>/` e grava `run.json` (semente, xApps, configuração do atacante), que marca a execução como concluída.

Cada execução leva o tempo simulado mais ~3 min de instalação; a matriz completa com 6 sementes (66 execuções) leva ~22 h com 3 min de instalação por execução, ou ~28 h se a instalação levar 6 min. Com menos de 6 sementes nenhum teste pareado chega a p < 0,05 (o CHORD usa 30).

Opções: `--sim-time 300 --warmup-time 50` (teste curto), `--seeds 1-30` ou `--seeds "1 4 7"` (`--rng-run N` equivale a `--seeds N`), `--results-dir <dir>`, `--ns3-dir <dir>`, `--force`; veja `./run_experiment.sh --help`.

**Modelo de RAN.** `--ns3-program` escolhe o programa do ns-3:

| Programa | Modelo | UEs (padrão) | Velocidade |
|---|---|---|---|
| `nori-cmf` (padrão) | analítico, calibrado contra os CSVs do artigo | 380 | tempo real |
| `nori-cmf-5gLena` | pilha completa do 5G-LENA (PHY, MAC, RLC, PDCP, RRC, X2) | 38 | 0,04× a 0,08× o tempo real |

`--n-ue N` muda o número de UEs. Com o `nori-cmf-5gLena`, `--sim-time` é tempo simulado: `--sim-time 120` leva de 25 a 50 min por execução, e o acompanhamento usa o tempo simulado que o programa imprime. Ele não tem controle de admissão, então não há bloqueio de chamada (`Number of CBs` sai zero). Veja a seção 18 de `nori-cmf/docs/nori-cmf.md`.

```bash
./run_experiment.sh --skip-build --ns3-program nori-cmf-5gLena --n-ue 19 \
    --scenarios iacm_nominal --sim-time 120 --warmup-time 20 --results-dir results-5glena
```

### Interromper e retomar

Se a campanha parar no meio (queda de energia, travamento da VM, Ctrl-C), rode o mesmo comando de novo. O script mostra o que já foi feito e pergunta se deve continuar (`c`), começar do zero (`z`) ou sair (`q`).

| Opção | Efeito |
|---|---|
| `--resume` | continua sem perguntar (é o padrão quando não há terminal) |
| `--restart` | começa do zero sem perguntar; os resultados anteriores vão para `results-archive-<data>/` |

Ao continuar, o que está concluído e válido é mantido, e o que foi interrompido recomeça do início. O estado fica em `results/campaign.json`. Uma execução é válida quando:

- o `run.json` está completo e tem a mesma semente, `--sim-time`, `--warmup-time` e modelo de RAN (`--ns3-program`, `--n-ue`);
- o ns-3 perdeu no máximo 1 % das requisições ao CM (`--max-cm-loss`);
- as células receberam exatamente 19 inscrições E2 por xApp (`Received RIC-SUBSCRIPTION-REQUEST` no `ns3.log`).

Se `--sim-time`, `--warmup-time` ou o modelo de RAN mudaram, só é possível começar do zero ou usar outro `--results-dir`. `--force` refaz também as execuções já concluídas. Use-o com `--no-auto-recover`: com a recuperação automática, cada retomada recomeçaria a lista inteira.

Para a campanha sobreviver ao fechamento do terminal, rode-a no `tmux`:

```bash
tmux new -s iacm
cd ~/O-RAN_IACM_NORI
./run_experiment.sh --skip-build --scenarios matrix --seeds 1-6 --resume
# Ctrl-b d sai sem parar a campanha; "tmux attach -t iacm" volta a ela
```

O CMF e o Intent-Aware usam a mesma RIC, então só uma campanha roda por vez. Eles também publicam a imagem do CM com a mesma tag (`127.0.0.1:5001/conflictmgr:1.0.0`): ao trocar de projeto, rode a primeira vez **sem** `--skip-build`.

### Recuperação automática

Antes de cada execução, e depois de um erro, o script procura e tenta reparar estes problemas do cluster:

- pods em execução que ficaram `Ready=False` depois de o nó passar por `NotReady`;
- DNS do cluster sem resposta (`lookup service-ricplt-dbaas-tcp.ricplt: i/o timeout`);
- API REST do `submgr` sem resposta.

Uma execução é interrompida se o CM ficar cerca de 3 min sem responder ou se ela passar de 1,5 vez o tempo simulado mais 5 min. Depois do reparo, o script continua de onde parou. Ele desiste após 3 recuperações seguidas sem nenhuma execução nova concluída (`--max-recoveries N` muda o limite). `--no-auto-recover` desliga o reparo: o script para no primeiro erro.

O script também confere se as inscrições E2 chegaram às células e, depois do aquecimento, se há decisões de todos os xApps que deveriam emiti-las. Se algo faltar, ele reinicia o `rtmgr` e o `submgr`, apaga do SDL as inscrições antigas e repete a execução, até 3 tentativas.

**Opcional: liberar o reinício do kubelet.** Reiniciar o kubelet atualiza o estado dos pods sem derrubá-los, mas exige `sudo`. Sem essa permissão, o script recria os pods afetados; se o `dbaas` estiver entre eles, o conteúdo do SDL é perdido, e o script reinicia também `e2mgr`, `submgr`, `rtmgr` e `appmgr`. Para liberar só esse comando, sem senha:

```bash
echo "$USER ALL=(root) NOPASSWD: $(command -v systemctl) restart kubelet" | sudo tee /etc/sudoers.d/nori-kubelet
sudo chmod 440 /etc/sudoers.d/nori-kubelet
sudo visudo -c    # confere a sintaxe
```

## Resultados

O CM grava, por execução, os arquivos do `simulation_results` de Adamczyk & Kliks (mesmo formato: nomes, cabeçalhos, números como o `repr()` do Python, fim de linha CRLF) e a trilha de auditoria do Intent-Aware:

| Arquivo | Conteúdo |
|---|---|
| `avail_*.csv` | disponibilidade média das BSs a cada segundo (carga = 1 − avail) |
| `satis_*.csv` | satisfação média dos usuários a cada segundo |
| `lb_*.csv` | índice de Jain das cargas |
| `bs-<id>_*.csv` | disponibilidade, CIO, histerese e TTT de cada BS (os parâmetros são as decisões **permitidas pelo CM**) |
| `ho_*.csv`, `pp_*.csv` | handovers e ping-pongs (os ping-pongs são derivados pelo CM) |
| `rlf_*.csv`, `cb_*.csv` | falhas de enlace e bloqueios de chamada |
| `verdict_*.csv` | **todo** veredito do CR Agent: `time,source,cell,parameter,value,allowed,reason,winner,conflicts` |
| `signal_*.csv` | todo sinal do CMF: DCD/ICD, restrição, suspensão, escalonamento, relato de falha, monitoramento (`time,type,origin,cell,actors,source`) |

Os tempos da trilha de auditoria estão na mesma base dos demais arquivos (tempo de simulação informado pelo ns-3), então o aquecimento é filtrado do mesmo jeito. A trilha substitui o log do pod como fonte das métricas: o kubelet rotaciona o log, e só os vereditos com conflito vão para ele. Os arquivos ficam em `/var/lib/conflictmgr/results/intent_aware_origin_cmf/` no nó (hostPath do chart) e são copiados para `results/seed-<n>/<cenário>/`.

```bash
python3 compute_results.py results/ --warmup 150
```

`compute_results.py` (só biblioteca padrão) calcula, após o aquecimento:

- **rede:** carga média, satisfação média, bloqueios de chamada, RLFs, handovers, ping-pongs, índice de Jain, CIO/histerese/TTT médios;
- **segurança** (o atacante é todo ator `Attacker*`): `attack_success` (decisões do atacante permitidas / emitidas), `containment_s` (da primeira decisão do atacante ao primeiro bloqueio de segurança dele), `legit_fp` e `legit_fp_max_xapp` (decisões legítimas bloqueadas por `restricted`, `suspended`, `throttled` ou `unregistered_actor`; agregado e pior xApp), `legit_quarantine` (quarentena, a resposta esperada sob Cm-2/Cm-3), `legit_priority_block` (arbitragem), restrições e suspensões contra o atacante e contra xApps legítimos, `attribution_precision` e os sinais por origem (CAI, CA_F, CA_I, CU);
- **comparações pareadas:** cada cenário contra a sua referência, nas sementes comuns: diferença média com IC 95%, Wilcoxon bilateral (exato sem empates e até 25 pares), correlação rank-bisserial e p de Holm por cenário.

Saídas em `results/`: `runs.csv` (uma linha por semente e cenário), `actors.csv` (vereditos por ator e motivo), `scenarios.csv` (média e IC 95% por cenário) e `paired.csv`.

## Execução manual, passo a passo

O que o `run_experiment.sh` faz, para um cenário, à mão:

```bash
# 1. Conflict Manager Intent-Aware (prioridade do operador: MRO antes de MLB)
cd ~/O-RAN_IACM_NORI/ric-plt-conflictmgr-iacm
./deploy/deploy.sh --mode intent_aware_origin_cmf --priority MRO,MLB

# 2. xApps (onboard + build + install)
cd ~/O-RAN_IACM_NORI/xapp-MRO && bash update_xapp.sh
cd ~/O-RAN_IACM_NORI/xapp-MLB && bash update_xapp.sh

# 3. ns-3 com E2, sem a emulação interna, reportando ao CM
E2TERM_IP=$(kubectl get pods -n ricplt -o wide | grep e2term-alpha | awk '{print $6}')
CM_IP=$(kubectl get svc -n ricplt service-ricplt-conflictmgr-http -o jsonpath='{.spec.clusterIP}')
cd ~/ns-3-dev
./ns3 run "nori-cmf --useE2=1 --ipE2TermRic=$E2TERM_IP --emulateXapps=0 --cmUrl=http://$CM_IP:8080"

# 4. em outro terminal, depois do E2 setup das 19 células
bash ~/O-RAN_IACM_NORI/xapp-MRO/resubscribe.sh
bash ~/O-RAN_IACM_NORI/xapp-MLB/resubscribe.sh
```

As 19 células devem completar o E2 setup (`[E2AP] Received SETUP-RESPONSE-SUCCESS` no log da simulação). Os CSVs do cenário aparecem em `/var/lib/conflictmgr/results/intent_aware_origin_cmf/`; `curl http://$CM_IP:8080/ric/v1/cmf/results` lista os arquivos da execução corrente.

## Verificando se o CM está detectando e mitigando conflitos

Sem depender da simulação, chame o CM diretamente:

```bash
CM_IP=$(kubectl get svc -n ricplt service-ricplt-conflictmgr-http -o jsonpath='{.spec.clusterIP}')

curl -s -X POST http://$CM_IP:8080/ric/v1/cmf/evaluate \
  -d '{"source":"MRO","cellId":20,"parameterId":2,"value":1.5}'
# {"allowed":true,"recordId":"..."}

curl -s -X POST http://$CM_IP:8080/ric/v1/cmf/evaluate \
  -d '{"source":"MLB","cellId":20,"parameterId":1,"value":3.0}'
# {"allowed":false,"reason":"ICD indirect conflict with MRO's 'HOHysteresis'=1.5 on Cell:20 (prioritized: MRO)",...}
```

A segunda chamada propõe uma mudança de CIO na mesma célula em que o MRO acabou de mudar a histerese — conflito indireto (grupo `CellAffectHandoverBoundary`) — e é bloqueada no modo "priorizar MRO". Os conflitos detectados ficam em `GET /ric/v1/cmf/conflicts`; as tabelas do CMF em `GET /ric/v1/cmf/tables/<tabela>`.

Para ver o laço fechado com a simulação, acompanhe os logs do MRO ou do MLB:

```bash
kubectl logs -n ricxapp -f deploy/ricxapp-xappmro | grep "Cell NRCellDU"
```

```text
Cell NRCellDU_12: ho=11 pp_ratio=27.3% rlf_ratio=9.1% -> hysteresis=1.0dB ttt=0.1s (was hysteresis=1.0 ttt=0.08)
Cell NRCellDU_12: ho=12 pp_ratio=25.0% rlf_ratio=8.3% -> hysteresis=1.0dB ttt=0.08s (was hysteresis=1.0 ttt=0.1)
```

O `(was ...)` de uma linha bate com o valor que a linha anterior, para a mesma célula, mandou aplicar: a decisão foi permitida pelo CM, saiu como RIC Control Request, foi aplicada pelo `nori-cmf.cc` e voltou na indicação KPM seguinte. Os mesmos valores aparecem no `bs-12_*.csv` do CM.

## Problemas conhecidos

- **A VM pode congelar por cerca de um minuto** (`watchdog: BUG: soft lockup - CPU#3 stuck for ...`, em todas as CPUs ao mesmo tempo). A pausa vem do hospedeiro (VirtualBox), não do experimento. Com os 40 s padrão do Kubernetes, o nó passa a `NotReady` e os pods podem continuar `Ready=False` depois disso, o que derruba o DNS e o CM. Para tolerar essas pausas, acrescente ao `command` de `/etc/kubernetes/manifests/kube-controller-manager.yaml` (o kubelet reinicia o componente sozinho; não deixe cópias do arquivo nesse diretório, pois ele as executaria também):
  ```yaml
      - --node-monitor-grace-period=5m
      - --pod-eviction-timeout=10m
  ```
  Isso evita a quebra do cluster, não a pausa. **Um congelamento curto não invalida a execução, mas pode distorcê-la:** as decisões acumuladas chegam ao CM de uma vez, e ele as trata como rajada e bloqueia xApps legítimos (`throttled`, `suspended`). Em três execuções com pausas de 58 s a 281 s, o `legit_fp` ficou entre 0,35 e 0,50; a mediana das 66 execuções da campanha foi 0,012. Antes de usar os resultados, procure em `verdict_*.csv` intervalos longos sem decisões e refaça essas execuções (apague o `run.json` delas e rode com `--resume`).
- **O `e2term` não aceita conexões E2 simultâneas.** Ele aceita só uma associação SCTP por evento do epoll; quando as 19 células conectavam no mesmo instante, só 4 recebiam resposta ao E2 setup e os xApps controlavam 1 ou 2 células. O `nori-cmf` agora conecta uma célula a cada 500 ms (`--e2StartSpacing`), e as 19 completam o setup. Depois de uma rodada com esse problema, conexões presas na fila do `e2term` podem fazer 1 ou 2 células falharem na rodada seguinte; elas se resolvem sozinhas na próxima. Confira no log do ns-3: `grep -c SETUP-RESPONSE-SUCCESS results/seed-<n>/ns3-<cenário>/ns3.log` deve dar 19.
- **O `submgr` desta RIC trava ao fundir inscrições.** Quando dois xApps pedem a mesma inscrição E2 (mesmo nó, RAN function, triggers e ações), o `submgr` tenta fundi-las e deixa de responder (nem `GET /ric/v1/subscriptions` responde); os xApps seguintes ficam sem RIC Indications. Por isso cada xApp se inscreve com um RIC Action ID próprio (MRO 0, MLB 1, ML 2, Focused 3, Attacker 4) e o `nori-cmf.cc` guarda uma inscrição KPM por Action ID em cada célula, enviando a mesma indicação (montada uma vez, sem sorteios) a todas; o `run_experiment.sh` inscreve os xApps um de cada vez e confere no `submgr` que cada um cobre todos os nós conectados. Se o `submgr` ainda assim travar, o `run_experiment.sh` o reinicia.
- **O `submgr` pode aceitar inscrições e não entregá-las ao `e2term`.** A API lista todas as inscrições, mas as células não recebem nenhuma, ou só parte delas, e a execução fica sem decisões (no log do `submgr`: `rmrSendToE2T: Send failed`). Só reiniciar o pod pode não bastar: ao iniciar, o `submgr` 0.10.1 apaga as inscrições antigas que encontra no SDL e pode entrar em `CrashLoopBackOff` se o RMR ainda não estiver pronto. O `run_experiment.sh` detecta a falha, para o `submgr`, apaga do SDL as chaves `{submgr_restSubsDb}*` e `{submgr_e2SubsDb}*`, recria o `rtmgr` e inicia o `submgr` de novo.
- **xApps removidos continuam registrados no `appmgr`.** O `dms_cli uninstall` derruba o pod sem que o xApp se desregistre, e o `rtmgr` continua tentando enviar rotas ao endpoint inexistente; o `run_experiment.sh` desregistra esses xApps (`POST /ric/v1/deregister` no `appmgr`) antes de cada cenário.
- **`e2term` pode crashar ao final de uma simulação.** Quando o `nori-cmf` termina, as 19 conexões SCTP fecham quase ao mesmo tempo; isso expõe um bug pré-existente no `e2term` do RIC (`free(): invalid pointer`, não relacionado a este repositório) que derruba o pod com alguma frequência. O Kubernetes reinicia o pod sozinho em 1–2 minutos — espere `kubectl get pods -n ricplt` mostrar `1/1` de novo antes de rodar outra simulação (o `run_experiment.sh` espera sozinho e relê o IP do pod).
- **Resubscrição pode demorar em clusters com histórico.** `bash resubscribe.sh` retorna imediatamente (o trabalho roda em segundo plano dentro do pod), mas, se o RIC acumulou muitos registros de gNBs antigos/obsoletos ao longo do tempo (comum depois de várias rodadas de teste), o ciclo completo de cancelar+recriar assinaturas pode levar vários minutos — em testes com um cluster bastante usado, chegou a não terminar dentro da janela de uma simulação de ~2 minutos. Enquanto os xApps não estiverem inscritos, nenhuma decisão chega às células e os parâmetros ficam nos valores iniciais: o `run_experiment.sh` interrompe e repete a execução se faltarem inscrições nas células ou decisões de algum xApp logo após o aquecimento. Use a verificação direta via `/ric/v1/cmf/evaluate` (seção anterior) para confirmar que o CM em si está saudável.
- **O CM é consultivo.** Cada xApp consulta `/ric/v1/cmf/evaluate` e ele mesmo envia o RIC Control Request. Sem veredito válido do CM, os xApps legítimos (MRO, MLB, ML e Focused) bloqueiam a decisão (*fail-closed*, `CMF verdict unavailable` no log), como no CMF do artigo; o MRO e o MLB têm o mesmo código do O-RAN_CMF_NORI. Só o Attacker aplica a decisão sem veredito (*fail-open*, `CMF unreachable, allowing by default`), de propósito: o adversário não espera a permissão do CM. O `run_experiment.sh` conta esses avisos em cada rodada e os grava no `run.json` (`cmfVerdictUnavailable`): uma rodada com avisos teve decisões sem mitigação ou descartadas. A contenção do atacante, portanto, vale para um atacante que consulta o CM, e a identidade é o campo `source` declarado pelo xApp (um atacante que se declare `MLB` herda o escopo do MLB). O caminho com aplicação centralizada (`controls.cmf.intent.cycleOnly` + gateway mTLS) existe no chart, mas não é usado pelo `run_experiment.sh`. Registre isso como ameaça à validade ao relatar os resultados.
- **O `Attacker` não está na lista de xApps autorizados do CM.** Os escopos padrão (`defaultIntentScopes`, em `ric-plt-conflictmgr-iacm/cmf/intentaware.go`) incluem só MRO, MLB, ML e Focused. As decisões do atacante, inclusive com as identidades `Attacker-r<n>`, são recusadas desde a primeira, quase sempre por `unregistered_actor`. Por isso `attack_success` = 0 e `containment_s` = 0 mostram o efeito dessa lista, não a detecção do comportamento malicioso. Para avaliar a detecção é preciso um cenário com o atacante autorizado em `controls.cmf.intent.scopes`.
- **Os arquivos em `/var/lib/conflictmgr/results` pertencem ao root** (gravados pelo pod). Podem ser lidos e copiados normalmente; para apagá-los use `sudo`.
- **Cuidado ao dar `git pull` neste repositório com alterações locais não commitadas.** Se houver mudanças pendentes (por exemplo, geradas por uma sessão anterior deste mesmo projeto) e o histórico remoto tiver divergido, um `git pull` pode gerar conflitos de merge; se resolvidos incorretamente (ou commitados sem resolver), os marcadores `<<<<<<<`/`=======`/`>>>>>>>` acabam parando dentro dos arquivos versionados — inclusive em código C++/Python, quebrando o build. Antes de um `git pull`, rode `git status` e `git stash` (ou commit) qualquer alteração pendente; depois do pull, é boa prática rodar `grep -rn "^<<<<<<< \|^=======$\|^>>>>>>> "` na árvore para confirmar que nada ficou malresolvido.

O `README.md` de cada xApp traz uma seção de troubleshooting mais completa, incluindo como diagnosticar `CrashLoopBackOff` e reinícios por falha do *liveness probe* (exit code 137).

## Referências

- Framework de mitigação de conflitos: [Adamczyk & Kliks, "Conflict Mitigation Framework and Conflict Detection in O-RAN Near-RT RIC", IEEE ComMag 2023](https://arxiv.org/abs/2305.07117)
- Especificação do cenário e material suplementar: [`czezy/O-RAN_CMF_CM2023`](https://github.com/czezy/O-RAN_CMF_CM2023)
- Módulo NORI: [`lasseufpa/nori`](https://github.com/lasseufpa/nori)
- xApp base: [`LABORA-INF-UFG/xapp-nori`](https://github.com/LABORA-INF-UFG/xapp-nori)
- Documentação completa do cenário: [`nori-cmf/docs/nori-cmf.md`](nori-cmf/docs/nori-cmf.md)
- 3GPP TR 38.901 (modelo de canal UMa) e TS 38.331 (parâmetros de handover: CIO, histerese, TTT)
