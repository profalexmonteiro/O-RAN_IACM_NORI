# <a id="topo"></a>O-RAN_CMF_NORI — documentação de referência

Referência gerada a partir dos comentários do código (em PT-BR). Para instalar e rodar o experimento, comece pelo `README.md` da raiz; para o cenário de rede, `nori-cmf/docs/nori-cmf.md`; para a API REST e os CSVs do Conflict Manager, `ric-plt-conflictmgr/README.md`.

Para regenerar depois de mudar o código: `docs/generate_docs.sh`.

## <a id="Conflict-Manager-Go-ric-plt-conflictmgr"></a>Conflict Manager (Go, ric-plt-conflictmgr)

Componente CM da Near-RT RIC: o CMF de Adamczyk & Kliks.

| Fonte | Resumo |
|---|---|
| [conflict-manager/cmf](go/cmf.md) | Package cmf implementa o Conflict Mitigation Framework (CMF), o componente CM (Conflict Management) da Near-RT RIC descrito por C. Adamczyk e A. Kliks, "Conflict Mitigation Framework and Conflict Detection in O-RAN Near-RT RIC", IEEE Communications Magazine, dez. 2023 (DOI 10.1109/MCOM.018.2200752). |
| [conflict-manager/config](go/config.md) | Package config lê a configuração do Conflict Manager, que fica na seção "controls" do arquivo de configuração do xapp-frame (ver config/config-file.json e helm/conflictmgr/values.yaml). |
| [conflict-manager/constants](go/constants.md) | Package constants reúne as constantes compartilhadas pelos pacotes do Conflict Manager: as rotas da API REST, os tipos de recurso das requisições de E2 guidance (herdadas da Fase 1 do Conflict Manager da O-RAN SC) e o controlTimespan padrão dessas requisições. |
| [conflict-manager/csvresults](go/csvresults.md) | Package csvresults grava os arquivos CSV de resultados da avaliação do CMF de Adamczyk & Kliks, exatamente no layout do diretório "simulation_results" do repositório suplementar (<https://github.com/czezy/O-RAN_CMF_CM2023>): |
| [conflict-manager/main](go/main.md) | Comando conflictmgr: o Conflict Manager, componente CM da Near-RT RIC. |
| [conflict-manager/procedures](go/procedures.md) | Package procedures expõe a API REST do Conflict Manager (componente CM da Near-RT RIC). As rotas são registradas no servidor HTTP do xapp-frame (porta 8080, Service service-ricplt-conflictmgr-http.ricplt): |
| [conflict-manager/sdlstore](go/sdlstore.md) | Package sdlstore implementa o banco de dados do CMF ([cmf.Database]) sobre a Shared Data Layer (SDL) da Near-RT RIC, isto é, sobre o Redis do dbaas. |

## <a id="xApps-e-analise-Python"></a>xApps e análise (Python)

xApps MLB e MRO e o cálculo dos resultados da Fig. 6.

| Fonte | Resumo |
|---|---|
| [compute_results.py](python/compute_results.md) | Calcula os resultados do experimento do Intent-Aware CMF a partir dos arquivos CSV gravados pelo Conflict Manager (ric-plt-conflictmgr-iacm), com o desenho do simulador CHORD: os cenários rodam sobre as mesmas sementes do ns-3 e cada cenário de ataque é comparado, semente a semente, com o seu cenário de referência benigno. |
| [xapp-MLB/src/custom_xapp.py](python/xapp-MLB_src_custom_xapp.md) | Converte a carga da célula (0..1) em Cell Individual Offset (CIO) [dB]. |
| [xapp-MLB/src/main.py](python/xapp-MLB_src_main.md) | Ponto de entrada chamado pelo Dockerfile do xApp. |
| [xapp-MRO/src/custom_xapp.py](python/xapp-MRO_src_custom_xapp.md) | Converte a razão ping-pong/handover em Time-To-Trigger (TTT) [s]. |
| [xapp-MRO/src/main.py](python/xapp-MRO_src_main.md) | Ponto de entrada chamado pelo Dockerfile do xApp. |

## <a id="Cenario-ns-3-C"></a>Cenário ns-3 (C++)

RAN simulada com 19 estações base, ligada à RIC pela interface E2.

| Fonte | Resumo |
|---|---|
| [nori-cmf/examples/nori-cmf.cc](cpp/nori-cmf_cc.md) | Cenário de rede O-RAN com controle de handover MRO/MLB em conflito. |
| [nori-cmf/examples/nori-cmf-5gLena.cc](cpp/nori-cmf-5gLena_cc.md) | Cenário do nori-cmf (19 células, MRO e MLB disputando a fronteira de handover) sobre a pilha completa do 5G-LENA. |
