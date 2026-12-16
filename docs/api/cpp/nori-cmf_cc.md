# <a id="topo"></a>Fonte C++ nori-cmf/examples/nori-cmf.cc

Arquivo `nori-cmf/examples/nori-cmf.cc`.

## <a id="visao-geral"></a>Visão geral

Cenário de rede O-RAN com controle de handover MRO/MLB em conflito.

Reimplementação em nível de sistema do *cenário* documentado em <https://github.com/czezy/O-RAN_CMF_CM2023> (Conflict Mitigation Framework and Conflict Detection in O-RAN nRT-RIC, IEEE ComMag 2023). Aquele repositório traz a descrição do cenário e os arquivos de resultados brutos, mas nenhum código-fonte; por isso o modelo abaixo foi reconstruído a partir da especificação escrita e calibrado contra os CSVs publicados (veja as notas de "Calibração" junto de cada constante).

Este arquivo é, de propósito, *apenas* o lado RAN + E2 do experimento do artigo. O Conflict Mitigation Framework (CD Agent / CR Agent / PMon) **não** é implementado aqui: ele vive no Conflict Manager (`ric-plt-conflictmgr`), componente de plataforma da Near-RT RIC, exatamente onde o artigo o coloca. Este exemplo não tem noção alguma de "conflito": é um simulador fiel de RAN + nós E2 que aplica incondicionalmente qualquer RIC Control Request que receber, venha do xApp que vier.

Dois xApps normalmente rodam contra este cenário e disputam a fronteira de handover de cada célula:

- MRO (Mobility Robustness Optimization) escreve histerese e Time-To-Trigger, guiado pelas razões de ping-pong e de falha de enlace de rádio (RLF);
- MLB (Mobility Load Balancing) escreve o Cell Individual Offset, guiado pela utilização de PRBs da célula.

Como HOMeasurementOffset (CIO), HOHysteresis e HOTimeToTrigger pertencem ao grupo de parâmetros "CellAffectHandoverBoundary", decisões simultâneas dos dois xApps são um conflito *indireto* na taxonomia do CMF — detectá-lo e mitigá-lo é papel do Conflict Manager, não deste arquivo.

Cada célula é um nó E2 real: cria-se uma ns3::E2Termination por estação base, que se conecta à Near-RT RIC indicada por --ipE2TermRic e registra os service models KPM (função RAN 200) e RIC Control (função RAN 300). Os KPIs da célula vão para a RIC como indicações KPM, e as RIC Control Requests vindas de xApps reais são decodificadas e aplicadas à célula como chegam. Quando nenhum xApp da RIC controla um dado parâmetro, uma *emulação* MRO/MLB embutida (não é mecanismo de mitigação de conflitos — só um substituto dos xApps reais) mantém o laço de controle rodando para que o cenário seja reprodutível offline (--useE2=0), que é também como os CSVs de resultado são gerados. Como aqui não há CMF, rodar com --useE2=0 sempre se comporta como a linha de base "CM disabled" do artigo.

Com --cmUrl (endereço REST do Conflict Manager, ric-plt-conflictmgr) a simulação também informa ao CM o que só a RAN sabe: eventos de handover, RLF e bloqueio de chamada e as amostras por célula de disponibilidade / satisfação dos usuários (/ric/v1/cmf/results/events e /samples, gravados pelo CM no formato CSV do repositório de referência) e os dados de PM por célula (/ric/v1/cmf/pmdata, ImCD1). Para o experimento com os xApps reais use --emulateXapps=0, para que toda mudança de parâmetro passe pelo CM.

Uso:

```text
  ./ns3 run "nori-cmf -- --ipE2TermRic=10.244.0.108"
  ./ns3 run "nori-cmf -- --ipE2TermRic=10.244.0.108 --emulateXapps=0 --cmUrl=http://10.96.0.10:8080"
```

Com o CM do IACM em modo enforce (mTLS obrigatório), use a porta mTLS e o certificado do cliente (ric-plt-conflictmgr-iacm/deploy/pki/gen-pki.sh):

```text
  --cmUrl=https://10.96.0.10:8445 --cmTlsCert=ns3.crt --cmTlsKey=ns3.key
  --cmTlsCa=ca.crt --cmTlsServerName=service-ricplt-conflictmgr-http.ricplt
```

(exige OpenSSL na compilação: libssl-dev)

```text
  ./ns3 run "nori-cmf -- --useE2=0 --simTime=1000"
```

## <a id="opcoes"></a>Opções de linha de comando

Extraídas das chamadas `cmd.AddValue` de `main()`; as descrições são as do `--help`. Os valores padrão estão em `CmfConfig`.

| Opção | Descrição | Campo |
|---|---|---|
| `--simTime` | Total simulated time in seconds | `cfg.simTime` |
| `--stepTime` | UE position and measurement update period in seconds | `cfg.stepTime` |
| `--kpiPeriod` | KPI polling period in seconds | `cfg.kpiPeriod` |
| `--controlPeriod` | xApp decision period in seconds | `cfg.controlPeriod` |
| `--warmupTime` | Initial time discarded from the averages | `cfg.warmupTime` |
| `--nUe` | Number of user equipments | `cfg.nUe` |
| `--isd` | Inter-site distance in meters | `cfg.isd` |
| `--rxSensitivity` | UE receiver sensitivity in dBm | `cfg.rxSensitivityDbm` |
| `--rlfSinrThreshold` | SINR below which the link fails, in dB | `cfg.rlfSinrThresholdDb` |
| `--pingPongPeriod` | Ping-pong handover detection window in seconds | `cfg.pingPongPeriod` |
| `--mroWindow` | Statistics window of the MRO xApp in seconds | `cfg.mroWindow` |
| `--outputDir` | Directory receiving the CSV and JSON traces | `cfg.outputDir` |
| `--rngSeed` | RNG seed | `cfg.rngSeed` |
| `--rngRun` | RNG run number | `cfg.rngRun` |
| `--useE2` | Connect every cell to the Near-RT RIC over E2 | `cfg.useE2` |
| `--ipE2TermRic` | IP address of the RIC E2 termination | `cfg.ricIp` |
| `--e2Periodicity` | KPM indication period in seconds | `cfg.e2Periodicity` |
| `--e2StartSpacing` | Interval in ms between the E2 connections of consecutive cells (the e2term accepts only some of simultaneous SCTP associations) | `cfg.e2StartSpacingMs` |
| `--emulateXapps` | Run the built-in MRO/MLB emulation for parameters no real xApp drives (disable it in the experiment with the real xApps) | `cfg.emulateXapps` |
| `--cmUrl` | REST address of the Conflict Manager (<http://host:port>, or <https://host:port> with --cmTls*) receiving the RAN events, KPI samples and PM data; empty: no reporting | `cfg.cmUrl` |
| `--cmTlsCert` | https --cmUrl: client certificate (PEM, SAN urn:uuid:<id>) | `cfg.cmTlsCert` |
| `--cmTlsKey` | https --cmUrl: client private key (PEM) | `cfg.cmTlsKey` |
| `--cmTlsCa` | https --cmUrl: CA of the Conflict Manager certificate (PEM) | `cfg.cmTlsCa` |
| `--cmTlsServerName` | https --cmUrl: name in the Conflict Manager certificate (default: URL host), e.g. service-ricplt-conflictmgr-http.ricplt when the URL uses the ClusterIP | `cfg.cmTlsServerName` |
| `--cmPmData` | Also send per-cell PM data (ImCD1) to the Conflict Manager | `cfg.cmPmData` |

## <a id="declaracoes"></a>Declarações

### <a id="Constantes-do-cenario"></a>Constantes do cenário

#### <a id="N_BS"></a>N_BS

Número de estações base da implantação hexagonal (fileiras de 3-4-5-4-3).

```cpp
constexpr uint32_t N_BS = 19;
```

#### <a id="PRB_PER_CELL"></a>PRB_PER_CELL

PRBs por célula. Calibração: os traces publicados de "availability" por célula assumem exatamente 101 valores distintos em [0, 1], ou seja, uma grade de 100 PRBs.

```cpp
constexpr uint32_t PRB_PER_CELL = 100;
```

#### <a id="PRB_BANDWIDTH_HZ"></a>PRB_BANDWIDTH_HZ

Largura de banda do PRB: 12 subportadoras x 15 kHz.

```cpp
constexpr double PRB_BANDWIDTH_HZ = 12 * 15e3;
```

#### <a id="PLMN_ID"></a>PLMN_ID

Identidade PLMN usada em todo nó E2, como nos outros exemplos do nori.

```cpp
const std::string PLMN_ID = "111";
```

#### <a id="RAN_FUNCTION_KPM"></a>RAN_FUNCTION_KPM

IDs das funções RAN registradas na RIC.

```cpp
constexpr long RAN_FUNCTION_KPM = 200;
```

#### <a id="RAN_FUNCTION_RC"></a>RAN_FUNCTION_RC

```cpp
constexpr long RAN_FUNCTION_RC = 300;
```

### <a id="Configuracao"></a>Configuração

#### <a id="RanParameter"></a>enum class RanParameter

Parâmetros RAN disputados pelos dois xApps.

```cpp
enum class RanParameter
{
    Cio,          //!< HOMeasurementOffset, escrito pelo MLB
    Hysteresis,   //!< HOHysteresis, escrito pelo MRO
    TimeToTrigger //!< HOTimeToTrigger, escrito pelo MRO
};
```

#### <a id="CmfConfig"></a>struct CmfConfig

Todos os parâmetros do cenário. Os valores padrão reproduzem o experimento do artigo; quase todos podem ser alterados pela linha de comando (ver main()).

```cpp
struct CmfConfig
{
    // --- controle da simulação ---
    double simTime{1000.0};  //!< tempo total simulado [s]
    double stepTime{0.05};   //!< período de atualização de posição/medidas dos UEs [s]
    double kpiPeriod{1.0};   //!< período de coleta de KPIs [s]
    double controlPeriod{1.0}; //!< período de decisão dos xApps [s]
    double warmupTime{150.0};  //!< descartado das médias finais [s]
    uint32_t rngSeed{1};
    uint32_t rngRun{1};
    std::string outputDir{"cmf-output"};

    // --- implantação ---
    uint32_t nUe{380};       //!< 20 UEs por estação base
    double isd{1200.0};      //!< distância entre sítios [m], ver BuildBaseStations()
    Vector gridCentre{1000.0, 1000.0, 0.0}; //!< referencial das figuras do artigo

    // --- rádio da estação base ---
    /// Potência de transmissão por PRB [dBm]. O README de referência cita
    /// 28 dBm; tomada como referência de densidade espectral de potência (isto
    /// é, a potência que define o RSRP, 48 dBm sobre toda a portadora de 20 MHz)
    /// ela produz um link budget de macro que fecha, ao passo que 28 dBm
    /// espalhados por 20 MHz deixam toda a implantação abaixo do ruído térmico.
    double bsTxPowerDbm{28.0};
    double bsAntennaGainDb{2.0};
    double bsCableLossDb{2.0};
    double bsHeight{10.0};
    double centreFrequencyHz{2100e6};
    double bandwidthHz{20e6};

    // --- rádio do equipamento de usuário ---
    double ueAntennaGainDb{0.0};
    double ueCableLossDb{0.0};
    double ueHeight{1.6};
    uint32_t mimoStreams{2};      //!< 2x2 MIMO
    double mimoSinrThresholdDb{6.0}; //!< o rank 2 só é usado acima desta SINR
    double noiseFigureDb{7.0};
    /// Sensibilidade do receptor, por PRB. NOTA: o README de referência diz
    /// -80 dBm, o que no modelo 38.901 UMa a 2,1 GHz deixa toda a implantação
    /// sem cobertura; o padrão utilizável é a sensibilidade de referência de um
    /// receptor macro de 2,1 GHz sobre um PRB. Fica configurável.
    double rxSensitivityDbm{-120.0};

    // --- margens do 38.901 UMa, conforme o README de referência ---
    double bodyLossDb{1.0};
    double slowFadingMarginDb{4.0};
    double foliageLossDb{4.0};
    double interferenceMarginDb{2.0};
    double rainMarginDb{0.0};
    /// Distância de correlação espacial do estado LOS/NLOS [m] (38.901: 50 m).
    double losCorrelationDistance{50.0};
    /// Limite superior da eficiência espectral por fluxo (tabela 2 de CQI do 3GPP).
    double maxSpectralEfficiency{5.5547};

    // --- mobilidade ---
    double pedestrianShare{0.8};
    double pedestrianSpeed{5.0};
    double vehicleSpeed{25.0};
    double directionChangeProb{0.0006}; //!< 0,06 % por atualização de posição

    // --- tráfego ---
    double attemptIntervalMean{20.0};
    double attemptIntervalStd{3.0};
    double connectionDurationMean{60.0};
    double connectionDurationStd{15.0};
    /// Perfis de usuário: taxa demandada [bps] e probabilidade de atribuição.
    double profileLowBps{96e3};
    double profileMediumBps{5000e3};
    double profileHighBps{24000e3};
    double profileLowProb{0.6};
    double profileMediumProb{0.3};

    // --- handover / robustez de mobilidade ---
    double defaultCio{0.0};
    double defaultHysteresis{1.0};    //!< menor valor que a tabela do MRO pode emitir
    double defaultTtt{0.08};          //!< menor valor que a tabela do MRO pode emitir
    double pingPongPeriod{10.0};      //!< [s]
    double mroWindow{240.0};          //!< janela estatística do xApp MRO [s]
    /// Limiar semelhante ao Qout. A implantação usa reúso total de frequência
    /// sem setorização, então a SINR na borda da célula é bem negativa; o
    /// valor foi calibrado nos traces de rlf publicados, cuja mediana de
    /// conn_sinr é -17,4 dB.
    double rlfSinrThresholdDb{-18.0};
    double rlfTimer{1.0};             //!< tempo abaixo do limiar antes de um RLF [s]
    uint32_t admissionCandidates{3};  //!< células tentadas antes de declarar um bloqueio

    // --- E2 / Near-RT RIC ---
    bool useE2{true};
    std::string ricIp{"10.244.0.108"};
    uint16_t ricPort{36422};
    uint16_t e2LocalPort{38470};
    /// Intervalo entre as conexões E2 de células consecutivas [ms]. O e2term do
    /// O-RAN SC aceita uma associação SCTP por evento do epoll: quando as 19
    /// células se conectam no mesmo instante, só algumas são aceitas e as
    /// demais nunca recebem a resposta de E2 setup.
    uint32_t e2StartSpacingMs{500};
    double e2Periodicity{1.0}; //!< período das indicações KPM [s]
    /// Emulação MRO/MLB embutida para os parâmetros que nenhum xApp real
    /// controla. Desative-a no experimento com os xApps reais.
    bool emulateXapps{true};

    // --- Conflict Manager (ric-plt-conflictmgr) ---
    std::string cmUrl;  //!< p.ex. http://10.96.0.10:8080; vazio: sem relatórios
    std::string cmTlsCert;       //!< https: certificado do cliente (PEM)
    std::string cmTlsKey;        //!< https: chave do cliente (PEM)
    std::string cmTlsCa;         //!< https: CA do certificado do CM (PEM)
    std::string cmTlsServerName; //!< https: nome no certificado do CM (padrão: host)
    bool cmPmData{true}; //!< também envia ao CM os dados de PM por célula (ImCD1)
};
```

### <a id="Modelo-de-radio-3GPP-TR-38.901-macro-urbano"></a>Modelo de rádio (3GPP TR 38.901, macro urbano)

#### <a id="UmaLosProbability"></a>UmaLosProbability()

TR 38.901 Tabela 7.4.2-1, probabilidade de LOS no UMa para hUT < 13 m.

```cpp
double
UmaLosProbability(double d2d)
```

#### <a id="UmaPathloss"></a>UmaPathloss()

TR 38.901 Tabela 7.4.1-1, perda de percurso no UMa [dB].

```cpp
double
UmaPathloss(double d2d, double hBs, double hUt, double fcGhz, bool los)
```

#### <a id="DbToLin"></a>DbToLin()

Converte dB (ou dBm) para escala linear (ou mW).

```cpp
double
DbToLin(double db)
```

#### <a id="LinToDb"></a>LinToDb()

Converte escala linear (ou mW) para dB (ou dBm).

```cpp
double
LinToDb(double lin)
```

### <a id="Tabelas-de-decisao-dos-xApps"></a>Tabelas de decisão dos xApps

As três tabelas abaixo são as publicadas no README de referência. Cada uma ganha um degrau extra, usado quando a razão satura em exatamente 100 %: os traces publicados por célula contêm CIO de 3,5 dB, histerese de 10 dB e TTT de 5,12 s, valores que não aparecem nas tabelas em si.

#### <a id="PingPongRatioToTtt"></a>PingPongRatioToTtt()

MRO: razão ping-pong/handover -> Time-To-Trigger [s].

```cpp
double
PingPongRatioToTtt(double ratio)
```

#### <a id="RlfRatioToHysteresis"></a>RlfRatioToHysteresis()

MRO: razão RLF/handover -> histerese [dB].

```cpp
double
RlfRatioToHysteresis(double ratio)
```

#### <a id="LoadToCio"></a>LoadToCio()

MLB: carga da célula -> Cell Individual Offset [dB].

```cpp
double
LoadToCio(double load)
```

### <a id="Decisao-de-controle"></a>Decisão de controle

#### <a id="ControlDecision"></a>struct ControlDecision

Uma decisão de controle de um xApp, isto é, o conteúdo de uma mensagem E2 Control. Detectar/mitigar conflitos não é papel deste arquivo (ver o Conflict Manager, ric-plt-conflictmgr); aqui a decisão é aplicada incondicionalmente, venha de quem vier.

```cpp
struct ControlDecision
{
    uint32_t cellId{0}; //!< célula alvo
    RanParameter parameter{RanParameter::Cio};
    double value{0.0};
};
```

### <a id="Funcoes-auxiliares-de-geometria"></a>Funções auxiliares de geometria

#### <a id="InsidePolygon"></a>InsidePolygon()

Teste de ponto no polígono por ray casting.

```cpp
bool
InsidePolygon(const std::vector<Vector>& poly, const Vector& p)
```

#### <a id="JainFairness"></a>JainFairness()

Índice de justiça de Jain; NaN quando todas as amostras são zero.

```cpp
double
JainFairness(const std::vector<double>& x)
```

### <a id="Relatorios-ao-Conflict-Manager"></a>Relatórios ao Conflict Manager

#### <a id="CmTlsConfig"></a>struct CmTlsConfig

Credenciais do cliente para --cmUrl=https://... (mTLS com o CM do IACM: a identidade do cliente é o SAN URI urn:uuid do certificado).

```cpp
struct CmTlsConfig
{
    std::string cert;       //!< certificado do cliente (PEM)
    std::string key;        //!< chave do cliente (PEM)
    std::string ca;         //!< CA que assinou o certificado do CM (PEM)
    std::string serverName; //!< nome no certificado do CM; vazio: o host da URL
};
```

#### <a id="CmReporter"></a>class CmReporter

Envia documentos JSON (POST) à interface REST do Conflict Manager (ric-plt-conflictmgr). As requisições são enfileiradas e enviadas em ordem por uma thread de trabalho, para que a rede nunca bloqueie o simulador de tempo real.

<http://host:port> envia em claro, como antes. <https://host:port> exige TLS 1.3 com certificado de cliente (CmTlsConfig) e verifica o certificado do CM contra a CA e o nome do servidor.

```cpp
class CmReporter
{
  public:
    ~CmReporter()
    {
        Stop();
#if NORI_CM_TLS
        if (m_ctx != nullptr)
        {
            SSL_CTX_free(m_ctx);
        }
#endif
    }

    /// Interpreta http[s]://host:port[/] e inicia a thread de trabalho. Em
    /// caso de erro, error explica o motivo.
    bool Start(const std::string& url, const CmTlsConfig& tls, std::string& error)
    {
        std::string scheme = "http://";
        if (url.compare(0, 8, "https://") == 0)
        {
            scheme = "https://";
            m_tls = true;
        }
        else if (url.compare(0, scheme.size(), scheme) != 0)
        {
            error = "expected http://host:port or https://host:port";
            return false;
        }
        std::string hostPort = url.substr(scheme.size());
        while (!hostPort.empty() && hostPort.back() == '/')
        {
            hostPort.pop_back();
        }
        if (hostPort.find('/') != std::string::npos)
        {
            return false;
        }
        const size_t colon = hostPort.rfind(':');
        m_host = (colon == std::string::npos) ? hostPort : hostPort.substr(0, colon);
        m_port = (colon == std::string::npos) ? (m_tls ? "443" : "80") : hostPort.substr(colon + 1);
        if (m_host.empty() || m_port.empty())
        {
            error = "expected http://host:port or https://host:port";
            return false;
        }
        if (m_tls && !InitTls(tls, error))
        {
            return false;
        }
        m_running = true;
        m_worker = std::thread(&CmReporter::Worker, this);
        return true;
    }

    bool Enabled() const
    {
        return m_running;
    }

    void Post(const std::string& path, std::string body)
    {
        if (!m_running)
        {
            return;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_queue.size() >= MAX_QUEUE)
        {
            m_dropped++;
            return;
        }
        m_queue.emplace_back(path, std::move(body));
        m_cv.notify_one();
    }

    /// Envia o que está na fila e depois encerra a thread de trabalho.
    void Stop()
    {
        if (!m_running)
        {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
            m_cv.notify_one();
        }
        m_worker.join();
        m_running = false;
    }

    uint64_t Sent() const
    {
        return m_sent;
    }

    uint64_t Failed() const
    {
        return m_failed + m_dropped;
    }

  private:
    static constexpr size_t MAX_QUEUE = 100000;

    void Worker()
    {
        for (;;)
        {
            std::pair<std::string, std::string> req;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
                if (m_queue.empty())
                {
                    return;
                }
                req = std::move(m_queue.front());
                m_queue.pop_front();
            }
            bool ok = false;
            for (int attempt = 0; attempt < 3 && !ok; ++attempt)
            {
                int status = 0;
                std::string error;
                if (Send(req.first, req.second, status, error) && status == 200)
                {
                    ok = true;
                }
                else if (status >= 400 && status < 500)
                {
                    std::cerr << "CM rejected " << req.first << " (HTTP " << status << "): " << error
                              << "\n";
                    break; // a própria requisição está errada: sem nova tentativa
                }
                else
                {
                    if (attempt == 2)
                    {
                        std::cerr << "CM unreachable for " << req.first << ": " << error << "\n";
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(200 * (attempt + 1)));
                }
            }
            ok ? m_sent++ : m_failed++;
        }
    }

#if NORI_CM_TLS
    static std::string TlsError(const std::string& what)
    {
        char buf[256] = "";
        const unsigned long e = ERR_get_error();
        if (e != 0)
        {
            ERR_error_string_n(e, buf, sizeof(buf));
        }
        ERR_clear_error();
        return what + (e != 0 ? std::string(": ") + buf : std::string());
    }
#endif

    /// Prepara o contexto TLS 1.3 com o certificado do cliente e a CA do CM.
    bool InitTls(const CmTlsConfig& tls, std::string& error)
    {
#if NORI_CM_TLS
        if (tls.cert.empty() || tls.key.empty() || tls.ca.empty())
        {
            error = "https requires --cmTlsCert, --cmTlsKey and --cmTlsCa";
            return false;
        }
        m_serverName = tls.serverName.empty() ? m_host : tls.serverName;
        m_ctx = SSL_CTX_new(TLS_client_method());
        if (m_ctx == nullptr)
        {
            error = TlsError("SSL_CTX_new");
            return false;
        }
        SSL_CTX_set_min_proto_version(m_ctx, TLS1_3_VERSION);
        if (SSL_CTX_load_verify_locations(m_ctx, tls.ca.c_str(), nullptr) != 1)
        {
            error = TlsError("cannot load the CA " + tls.ca);
            return false;
        }
        if (SSL_CTX_use_certificate_chain_file(m_ctx, tls.cert.c_str()) != 1 ||
            SSL_CTX_use_PrivateKey_file(m_ctx, tls.key.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_check_private_key(m_ctx) != 1)
        {
            error = TlsError("cannot load the client certificate " + tls.cert);
            return false;
        }
        SSL_CTX_set_verify(m_ctx, SSL_VERIFY_PEER, nullptr);
        return true;
#else
        (void)tls;
        error = "https needs OpenSSL: install libssl-dev and rebuild nori-cmf";
        return false;
#endif
    }

    /// Um POST HTTP/1.1; preenche o código de status (0 quando não há resposta).
    bool Send(const std::string& path, const std::string& body, int& status, std::string& error)
    {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(m_host.c_str(), m_port.c_str(), &hints, &res) != 0 || res == nullptr)
        {
            error = "cannot resolve " + m_host;
            return false;
        }
        int fd = -1;
        for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next)
        {
            fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (fd < 0)
            {
                continue;
            }
            timeval tv{5, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
            {
                break;
            }
            close(fd);
            fd = -1;
        }
        freeaddrinfo(res);
        if (fd < 0)
        {
            error = "cannot connect to " + m_host + ":" + m_port;
            return false;
        }

#if NORI_CM_TLS
        SSL* ssl = nullptr;
        if (m_tls)
        {
            ssl = SSL_new(m_ctx);
            if (ssl == nullptr || SSL_set_fd(ssl, fd) != 1 ||
                SSL_set_tlsext_host_name(ssl, m_serverName.c_str()) != 1 ||
                SSL_set1_host(ssl, m_serverName.c_str()) != 1 || SSL_connect(ssl) != 1)
            {
                error = TlsError("TLS handshake with " + m_host + ":" + m_port + " (" +
                                 m_serverName + ")");
                if (ssl != nullptr)
                {
                    SSL_free(ssl);
                }
                close(fd);
                return false;
            }
        }
        auto write = [&](const char* p, size_t n) -> ssize_t {
            if (ssl != nullptr)
            {
                return SSL_write(ssl, p, static_cast<int>(n));
            }
            return send(fd, p, n, MSG_NOSIGNAL);
        };
        auto read = [&](char* p, size_t n) -> ssize_t {
            if (ssl != nullptr)
            {
                return SSL_read(ssl, p, static_cast<int>(n));
            }
            return recv(fd, p, n, 0);
        };
        auto finish = [&]() {
            if (ssl != nullptr)
            {
                SSL_shutdown(ssl);
                SSL_free(ssl);
            }
            close(fd);
        };
#else
        auto write = [&](const char* p, size_t n) -> ssize_t {
            return send(fd, p, n, MSG_NOSIGNAL);
        };
        auto read = [&](char* p, size_t n) -> ssize_t { return recv(fd, p, n, 0); };
        auto finish = [&]() { close(fd); };
#endif

        std::ostringstream req;
        req << "POST " << path << " HTTP/1.1\r\n"
            << "Host: " << m_host << ":" << m_port << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        const std::string data = req.str();
        size_t off = 0;
        while (off < data.size())
        {
            const ssize_t n = write(data.data() + off, data.size() - off);
            if (n <= 0)
            {
                finish();
                error = "send failed";
                return false;
            }
            off += static_cast<size_t>(n);
        }

        std::string resp;
        char buf[2048];
        ssize_t n;
        while ((n = read(buf, sizeof(buf))) > 0 && resp.size() < 65536)
        {
            resp.append(buf, static_cast<size_t>(n));
        }
        finish();
        // "HTTP/1.1 200 OK"
        if (resp.size() < 12 || resp.compare(0, 5, "HTTP/") != 0)
        {
            error = "no HTTP answer";
            return false;
        }
        status = std::atoi(resp.c_str() + resp.find(' ') + 1);
        const size_t bodyStart = resp.find("\r\n\r\n");
        error = (bodyStart == std::string::npos) ? "" : resp.substr(bodyStart + 4, 300);
        return true;
    }

    std::string m_host;
    std::string m_port;
    bool m_tls{false};
    std::string m_serverName;
#if NORI_CM_TLS
    SSL_CTX* m_ctx{nullptr};
#endif
    std::thread m_worker;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::pair<std::string, std::string>> m_queue;
    bool m_stopping{false};
    bool m_running{false};
    std::atomic<uint64_t> m_sent{0};
    std::atomic<uint64_t> m_failed{0};
    std::atomic<uint64_t> m_dropped{0};
};
```

#### <a id="JsonNum"></a>JsonNum()

Número JSON com precisão de ida e volta (o CM o reescreve com a representação mais curta, como o repr() do Python).

```cpp
std::string
JsonNum(double v)
```

#### <a id="WallClockRfc3339"></a>WallClockRfc3339()

Hora de relógio UTC, RFC 3339 com milissegundos (timestamp dos dados de PM).

```cpp
std::string
WallClockRfc3339()
```

### <a id="Entidades-da-simulacao"></a>Entidades da simulação

#### <a id="BaseStation"></a>struct BaseStation

Uma célula (estação base): posição, ocupação de PRBs, parâmetros de handover disputados pelos xApps, janelas de eventos do MRO e estado E2.

```cpp
struct BaseStation
{
    uint32_t id{0}; //!< id da célula, a partir de 1
    Vector pos;

    double cio{0.0};
    double hysteresis{1.0};
    double ttt{0.08};

    uint32_t prbUsed{0};
    double loadPrevStep{0.0}; //!< usado para ponderar a interferência entre células

    // Janelas deslizantes de eventos que alimentam o xApp MRO.
    std::deque<double> hoWindow;
    std::deque<double> ppWindow;
    std::deque<double> rlfWindow;

    // Contadores acumulados.
    uint64_t hoTotal{0};
    uint64_t ppTotal{0};
    uint64_t rlfTotal{0};

    // Estado E2.
    Ptr<E2Termination> e2Term;
    bool e2Subscribed{false};
    /// KPM subscriptions of the cell, one per RIC Action ID: every xApp subscribes
    /// with its own Action ID, so that the submgr does not merge the subscriptions
    /// (its merge path hangs on the Near-RT RIC of the VM). A new subscription with
    /// the Action ID of an earlier one (resubscription of the same xApp) replaces it.
    std::map<uint8_t, E2Termination::RicSubscriptionRequest_rval_s> e2Subs;
    /// Parâmetros que hoje pertencem a um xApp real na RIC; a emulação MRO/MLB
    /// embutida deixa de escrevê-los.
    std::set<RanParameter> ricOwned;

    double Load() const
    {
        return static_cast<double>(prbUsed) / PRB_PER_CELL;
    }

    double Availability() const
    {
        return 1.0 - Load();
    }

    uint32_t FreePrbs() const
    {
        return PRB_PER_CELL - std::min(prbUsed, PRB_PER_CELL);
    }
};
```

#### <a id="UserEquipment"></a>struct UserEquipment

Um usuário: mobilidade, perfil de tráfego, conexão atual e estado dos temporizadores de handover (A3/TTT) e de RLF.

```cpp
struct UserEquipment
{
    uint32_t id{0};
    Vector pos;
    double direction{0.0}; //!< [rad]
    double speed{0.0};
    uint8_t profile{0}; //!< 0 baixo, 1 médio, 2 alto
    double demandBps{0.0};

    int32_t servingBs{-1}; //!< índice no vetor de BSs, -1 quando ocioso
    int32_t previousBs{-1};
    double lastHoTime{-1e9};

    double connectionEnd{0.0};
    double nextAttempt{0.0};

    uint32_t prbNeeded{0};
    uint32_t prbAllocated{0};
    double satisfaction{0.0};
    double connSinrDb{-1e9};

    int32_t a3Target{-1}; //!< célula que atende hoje à condição de entrada do evento A3
    double a3Since{0.0};
    double lowSinrSince{-1.0}; //!< início do período atual abaixo do limiar

    // Estado LOS por BS, sorteado de novo quando o UE passa da distância de correlação.
    std::vector<char> los;
    Vector losRefPos;
};
```

### <a id="O-cenario"></a>O cenário

#### <a id="CmfSimulation"></a>class CmfSimulation

O cenário completo: constrói a rede, executa os laços de mobilidade/rádio, de controle e de KPIs, fala E2 com a RIC e relata ao Conflict Manager.

```cpp
class CmfSimulation
{
  public:
    /// Guarda a configuração e cria as variáveis aleatórias de chegada e de
    /// duração das conexões.
    explicit CmfSimulation(const CmfConfig& cfg);

    /// Monta o cenário (estações base, borda, UEs, traces, terminações E2,
    /// relatório ao CM) e agenda os laços periódicos: Step(), CollectKpis() e,
    /// se --emulateXapps, RunXapps().
    void Setup();
    /// Roda a simulação até simTime, esvazia a fila de eventos do CM e grava o
    /// resumo.
    void Run();

  private:
    // --- construção ---
    /// Cria as 19 estações base em fileiras de 3-4-5-4-3, espaçadas de uma ISD.
    void BuildBaseStations();
    /// Define o hexágono de cobertura em que os UEs nascem e se movem.
    void BuildBoundary();
    /// Sorteia posição, direção, velocidade, perfil de tráfego e estado LOS de
    /// cada UE dentro da área de cobertura.
    void BuildUsers();
    /// Abre os CSVs de trace (avail, satis, lb, cb, rlf, ho, pp e bs-<id>) no
    /// formato do repositório de referência.
    void OpenTraceFiles();
    /// Cria uma ns3::E2Termination por célula, registra as funções KPM (200) e
    /// RC (300) e conecta à RIC, espaçando as conexões (--e2StartSpacing).
    void SetupE2Terminations();

    // --- laço principal ---
    /// Um passo de simulação (stepTime): mobilidade, rádio, fim de conexões,
    /// RLF, handover, admissão e alocação de PRBs, nesta ordem.
    void Step();
    /// Move os UEs em linha reta; ao bater na borda, escolhem nova direção.
    void UpdateMobility();
    /// Recalcula a potência recebida e a SINR de cada par UE/célula, com a
    /// interferência ponderada pela carga do passo anterior.
    void UpdateRadio();
    /// Encerra as conexões cuja duração acabou e agenda a próxima tentativa.
    void ReleaseExpiredConnections();
    /// Derruba (RLF) as conexões que ficaram rlfTimer segundos abaixo do limiar
    /// de SINR ou da sensibilidade do receptor.
    void DetectRadioLinkFailures();
    /// Avalia o evento A3 (com CIO e histerese da célula servidora) e executa o
    /// handover depois de TTT segundos, se o destino tiver PRBs livres.
    void EvaluateHandovers();
    /// Admite os UEs ociosos na melhor de admissionCandidates células ou
    /// registra um bloqueio de chamada.
    void HandleConnectionAttempts();
    /// Recalcula a demanda de PRBs de cada UE e reparte proporcionalmente os
    /// PRBs das células sobrecarregadas; atualiza a satisfação dos usuários.
    void AllocateResources();

    // --- laço de controle ---
    /// Emulação MRO/MLB: a cada controlPeriod calcula histerese, TTT e CIO de
    /// cada célula pelas tabelas de decisão, só para os parâmetros que nenhum
    /// xApp real controla.
    void RunXapps();
    /// Aplica uma decisão de controle à célula alvo, sem arbitragem.
    void ApplyDecision(const ControlDecision& d);

    // --- relatórios ---
    /// A cada kpiPeriod grava disponibilidade média, satisfação média, índice
    /// de Jain e os parâmetros de cada célula, e informa o CM.
    void CollectKpis();
    /// Imprime e grava em summary.txt as médias e contagens pós-aquecimento.
    void WriteSummary();

    // --- Conflict Manager ---
    /// Acumula um evento (handover, RLF, bloqueio) para o próximo envio ao CM.
    void AddCmEvent(const std::string& json);
    /// Envia os eventos acumulados para /ric/v1/cmf/results/events.
    void FlushCmEvents();
    /// Envia ao CM os eventos pendentes, a amostra deste instante
    /// (/ric/v1/cmf/results/samples) e, com cmPmData, os dados de PM de cada
    /// célula com usuários (/ric/v1/cmf/pmdata, passo ImCD1).
    void ReportToCm();

    // --- E2 ---
    /// Trata a RIC Subscription Request da função KPM (thread do e2sim) e
    /// agenda o envio periódico das indicações na thread do simulador.
    void KpmSubscriptionCallback(uint32_t bsIdx, E2AP_PDU_t* pdu);
    /// Decodifica uma RIC Control Request (E2SM-RC) e agenda a aplicação de
    /// cada RANParameter-Item (1 = CIO, 2 = histerese, 3 = TTT, em mili-unidades).
    void RicControlCallback(uint32_t bsIdx, E2AP_PDU_t* pdu);
    /// Monta e envia a indicação KPM da célula (PRBs, UEs ativos, contadores de
    /// HO/ping-pong/RLF, parâmetros atuais e satisfação) e reagenda a próxima.
    void SendKpmIndication(uint32_t bsIdx);
    void AddKpmSubscription(uint32_t bsIdx, E2Termination::RicSubscriptionRequest_rval_s params);
    /// Marca o parâmetro como controlado por um xApp real (a emulação deixa de
    /// escrevê-lo) e aplica a decisão.
    void ApplyRicDecision(ControlDecision d);

    // --- auxiliares ---
    double Now() const
    {
        return Simulator::Now().GetSeconds();
    }

    void PruneWindow(std::deque<double>& w, double now) const
    {
        while (!w.empty() && w.front() < now - m_cfg.mroWindow)
        {
            w.pop_front();
        }
    }

    /// Potência recebida por PRB [dBm] da célula bsIdx no UE ue, com todas as margens.
    double RxPowerDbm(const UserEquipment& ue, uint32_t bsIdx) const;
    /// Número de PRBs de que ue precisa para atingir a taxa demandada com sinrDb.
    uint32_t PrbsNeeded(double demandBps, double sinrDb) const;
    /// Eficiência espectral [bit/s/Hz] para sinrDb: Shannon limitado pela
    /// tabela de CQI, com 2 fluxos MIMO acima de mimoSinrThresholdDb.
    double SpectralEfficiency(double sinrDb) const;
    /// Registra um handover (e, se for o caso, um ping-pong) na célula de
    /// origem e move os PRBs do UE para a célula de destino.
    void RecordHandover(UserEquipment& ue, int32_t fromBs, int32_t toBs);

    CmfConfig m_cfg;
    std::vector<BaseStation> m_bs;
    std::vector<UserEquipment> m_ue;
    std::vector<Vector> m_boundary;

    // Buffers de trabalho de cada passo: potência recebida e SINR de cada par UE/BS.
    std::vector<double> m_rxPowerDbm; //!< size nUe * N_BS
    std::vector<double> m_sinrDb;     //!< size nUe * N_BS

    // Variáveis aleatórias.
    Ptr<UniformRandomVariable> m_uniform;
    Ptr<NormalRandomVariable> m_attemptRv;
    Ptr<NormalRandomVariable> m_durationRv;

    // Arquivos de trace.
    std::ofstream m_availFile;
    std::ofstream m_satisFile;
    std::ofstream m_lbFile;
    std::ofstream m_cbFile;
    std::ofstream m_rlfFile;
    std::ofstream m_hoFile;
    std::ofstream m_ppFile;
    std::vector<std::ofstream> m_bsFiles;

    // Contadores agregados.
    uint64_t m_callBlockades{0};
    uint64_t m_handovers{0};
    uint64_t m_pingPongs{0};
    uint64_t m_rlfs{0};

    // Acumuladores pós-aquecimento.
    double m_availAcc{0.0};
    double m_satisAcc{0.0};
    double m_lbAcc{0.0};
    uint64_t m_availSamples{0};
    uint64_t m_satisSamples{0};
    uint64_t m_lbSamples{0};
    uint64_t m_cbAfterWarmup{0};
    uint64_t m_hoAfterWarmup{0};
    uint64_t m_ppAfterWarmup{0};
    uint64_t m_rlfAfterWarmup{0};

    // Relatórios ao Conflict Manager.
    CmReporter m_cm;
    std::string m_cmEvents; //!< eventos pendentes, objetos JSON separados por vírgula
    uint64_t m_pmEventId{0};
};
```

#### <a id="CmfSimulation::CmfSimulation"></a>CmfSimulation::CmfSimulation()

Guarda a configuração e cria as variáveis aleatórias de chegada e de duração das conexões.

```cpp
CmfSimulation::CmfSimulation(const CmfConfig& cfg)
```

### <a id="Construcao"></a>Construção

#### <a id="CmfSimulation::BuildBaseStations"></a>CmfSimulation::BuildBaseStations()

Cria as 19 estações base em fileiras de 3-4-5-4-3, espaçadas de uma ISD.

```cpp
void
CmfSimulation::BuildBaseStations()
```

#### <a id="CmfSimulation::BuildBoundary"></a>CmfSimulation::BuildBoundary()

Define o hexágono de cobertura em que os UEs nascem e se movem.

```cpp
void
CmfSimulation::BuildBoundary()
```

#### <a id="CmfSimulation::BuildUsers"></a>CmfSimulation::BuildUsers()

Sorteia posição, direção, velocidade, perfil de tráfego e estado LOS de cada UE dentro da área de cobertura.

```cpp
void
CmfSimulation::BuildUsers()
```

#### <a id="CmfSimulation::OpenTraceFiles"></a>CmfSimulation::OpenTraceFiles()

Abre os CSVs de trace (avail, satis, lb, cb, rlf, ho, pp e bs-<id>) no formato do repositório de referência.

```cpp
void
CmfSimulation::OpenTraceFiles()
```

#### <a id="CmfSimulation::SetupE2Terminations"></a>CmfSimulation::SetupE2Terminations()

Cria uma ns3::E2Termination por célula, registra as funções KPM (200) e RC (300) e conecta à RIC, espaçando as conexões (--e2StartSpacing).

```cpp
void
CmfSimulation::SetupE2Terminations()
```

#### <a id="CmfSimulation::Setup"></a>CmfSimulation::Setup()

Monta o cenário (estações base, borda, UEs, traces, terminações E2, relatório ao CM) e agenda os laços periódicos: Step(), CollectKpis() e, se --emulateXapps, RunXapps().

```cpp
void
CmfSimulation::Setup()
```

### <a id="Radio"></a>Rádio

#### <a id="CmfSimulation::RxPowerDbm"></a>CmfSimulation::RxPowerDbm()

Potência recebida por PRB [dBm] da célula bsIdx no UE ue, com todas as margens.

```cpp
double
CmfSimulation::RxPowerDbm(const UserEquipment& ue, uint32_t bsIdx) const
```

#### <a id="CmfSimulation::SpectralEfficiency"></a>CmfSimulation::SpectralEfficiency()

Eficiência espectral [bit/s/Hz] para sinrDb: Shannon limitado pela tabela de CQI, com 2 fluxos MIMO acima de mimoSinrThresholdDb.

```cpp
double
CmfSimulation::SpectralEfficiency(double sinrDb) const
```

#### <a id="CmfSimulation::PrbsNeeded"></a>CmfSimulation::PrbsNeeded()

Número de PRBs de que ue precisa para atingir a taxa demandada com sinrDb.

```cpp
uint32_t
CmfSimulation::PrbsNeeded(double demandBps, double sinrDb) const
```

#### <a id="CmfSimulation::UpdateRadio"></a>CmfSimulation::UpdateRadio()

Recalcula a potência recebida e a SINR de cada par UE/célula, com a interferência ponderada pela carga do passo anterior.

```cpp
void
CmfSimulation::UpdateRadio()
```

### <a id="Mobilidade"></a>Mobilidade

#### <a id="CmfSimulation::UpdateMobility"></a>CmfSimulation::UpdateMobility()

Move os UEs em linha reta; ao bater na borda, escolhem nova direção.

```cpp
void
CmfSimulation::UpdateMobility()
```

### <a id="Tratamento-de-conexoes"></a>Tratamento de conexões

#### <a id="CmfSimulation::ReleaseExpiredConnections"></a>CmfSimulation::ReleaseExpiredConnections()

Encerra as conexões cuja duração acabou e agenda a próxima tentativa.

```cpp
void
CmfSimulation::ReleaseExpiredConnections()
```

#### <a id="CmfSimulation::DetectRadioLinkFailures"></a>CmfSimulation::DetectRadioLinkFailures()

Derruba (RLF) as conexões que ficaram rlfTimer segundos abaixo do limiar de SINR ou da sensibilidade do receptor.

```cpp
void
CmfSimulation::DetectRadioLinkFailures()
```

#### <a id="CmfSimulation::RecordHandover"></a>CmfSimulation::RecordHandover()

Registra um handover (e, se for o caso, um ping-pong) na célula de origem e move os PRBs do UE para a célula de destino.

```cpp
void
CmfSimulation::RecordHandover(UserEquipment& ue, int32_t fromBs, int32_t toBs)
```

#### <a id="CmfSimulation::EvaluateHandovers"></a>CmfSimulation::EvaluateHandovers()

Avalia o evento A3 (com CIO e histerese da célula servidora) e executa o handover depois de TTT segundos, se o destino tiver PRBs livres.

```cpp
void
CmfSimulation::EvaluateHandovers()
```

#### <a id="CmfSimulation::HandleConnectionAttempts"></a>CmfSimulation::HandleConnectionAttempts()

Admite os UEs ociosos na melhor de admissionCandidates células ou registra um bloqueio de chamada.

```cpp
void
CmfSimulation::HandleConnectionAttempts()
```

#### <a id="CmfSimulation::AllocateResources"></a>CmfSimulation::AllocateResources()

Recalcula a demanda de PRBs de cada UE e reparte proporcionalmente os PRBs das células sobrecarregadas; atualiza a satisfação dos usuários.

```cpp
void
CmfSimulation::AllocateResources()
```

#### <a id="CmfSimulation::Step"></a>CmfSimulation::Step()

Um passo de simulação (stepTime): mobilidade, rádio, fim de conexões, RLF, handover, admissão e alocação de PRBs, nesta ordem.

```cpp
void
CmfSimulation::Step()
```

### <a id="Emulacao-dos-xApps-substitui-os-xApps-MRO-MLB-reais-nas-execucoes-offline"></a>Emulação dos xApps (substitui os xApps MRO/MLB reais nas execuções offline)

#### <a id="CmfSimulation::RunXapps"></a>CmfSimulation::RunXapps()

Emulação MRO/MLB: a cada controlPeriod calcula histerese, TTT e CIO de cada célula pelas tabelas de decisão, só para os parâmetros que nenhum xApp real controla.

```cpp
void
CmfSimulation::RunXapps()
```

#### <a id="CmfSimulation::ApplyDecision"></a>CmfSimulation::ApplyDecision()

Aplica uma decisão de controle à célula alvo, sem arbitragem.

```cpp
void
CmfSimulation::ApplyDecision(const ControlDecision& d)
```

### <a id="KPIs"></a>KPIs

#### <a id="CmfSimulation::CollectKpis"></a>CmfSimulation::CollectKpis()

A cada kpiPeriod grava disponibilidade média, satisfação média, índice de Jain e os parâmetros de cada célula, e informa o CM.

```cpp
void
CmfSimulation::CollectKpis()
```

### <a id="Relatorios-ao-Conflict-Manager"></a>Relatórios ao Conflict Manager

#### <a id="CmfSimulation::AddCmEvent"></a>CmfSimulation::AddCmEvent()

Acumula um evento (handover, RLF, bloqueio) para o próximo envio ao CM.

```cpp
void
CmfSimulation::AddCmEvent(const std::string& json)
```

#### <a id="CmfSimulation::FlushCmEvents"></a>CmfSimulation::FlushCmEvents()

Envia os eventos acumulados para /ric/v1/cmf/results/events.

```cpp
void
CmfSimulation::FlushCmEvents()
```

#### <a id="CmfSimulation::ReportToCm"></a>CmfSimulation::ReportToCm()

Envia ao CM os eventos pendentes, a amostra deste instante (/ric/v1/cmf/results/samples) e, com cmPmData, os dados de PM de cada célula com usuários (/ric/v1/cmf/pmdata, passo ImCD1).

```cpp
void
CmfSimulation::ReportToCm()
```

#### <a id="CmfSimulation::WriteSummary"></a>CmfSimulation::WriteSummary()

Imprime e grava em summary.txt as médias e contagens pós-aquecimento.

```cpp
void
CmfSimulation::WriteSummary()
```

### <a id="Interface-E2-com-a-Near-RT-RIC"></a>Interface E2 com a Near-RT RIC

#### <a id="CmfSimulation::KpmSubscriptionCallback"></a>CmfSimulation::KpmSubscriptionCallback()

Trata a RIC Subscription Request da função KPM (thread do e2sim) e agenda o envio periódico das indicações na thread do simulador.

```cpp
void
CmfSimulation::KpmSubscriptionCallback(uint32_t bsIdx, E2AP_PDU_t* pdu)
```

#### <a id="CmfSimulation::AddKpmSubscription"></a>CmfSimulation::AddKpmSubscription()

```cpp
void
CmfSimulation::AddKpmSubscription(uint32_t bsIdx, E2Termination::RicSubscriptionRequest_rval_s params)
```

#### <a id="CmfSimulation::SendKpmIndication"></a>CmfSimulation::SendKpmIndication()

Monta e envia a indicação KPM da célula (PRBs, UEs ativos, contadores de HO/ping-pong/RLF, parâmetros atuais e satisfação) e reagenda a próxima.

```cpp
void
CmfSimulation::SendKpmIndication(uint32_t bsIdx)
```

#### <a id="CmfSimulation::RicControlCallback"></a>CmfSimulation::RicControlCallback()

Decodifica uma RIC Control Request (E2SM-RC) e agenda a aplicação de cada RANParameter-Item (1 = CIO, 2 = histerese, 3 = TTT, em mili-unidades).

```cpp
void
CmfSimulation::RicControlCallback(uint32_t bsIdx, E2AP_PDU_t* pdu)
```

#### <a id="CmfSimulation::ApplyRicDecision"></a>CmfSimulation::ApplyRicDecision()

Marca o parâmetro como controlado por um xApp real (a emulação deixa de escrevê-lo) e aplica a decisão.

```cpp
void
CmfSimulation::ApplyRicDecision(ControlDecision d)
```

#### <a id="CmfSimulation::Run"></a>CmfSimulation::Run()

Roda a simulação até simTime, esvazia a fila de eventos do CM e grava o resumo.

```cpp
void
CmfSimulation::Run()
```

#### <a id="main"></a>main()

Lê as opções de linha de comando, zera o aquecimento se ele cobrir a execução inteira, fixa a semente, ativa o tempo real quando o E2 está ligado e executa o cenário.

```cpp
int
main(int argc, char* argv[])
```
