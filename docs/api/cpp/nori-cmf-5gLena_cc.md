# <a id="topo"></a>Fonte C++ nori-cmf/examples/nori-cmf-5gLena.cc

Arquivo `nori-cmf/examples/nori-cmf-5gLena.cc`.

## <a id="visao-geral"></a>Visão geral

Cenário do nori-cmf (19 células, MRO e MLB disputando a fronteira de handover) sobre a pilha completa do 5G-LENA.

O nori-cmf.cc reproduz o experimento do artigo do CMF (Adamczyk & Kliks, IEEE ComMag 2023) com um modelo analítico de RAN, calibrado contra os CSVs publicados e capaz de rodar 380 UEs em tempo real. Este arquivo roda o mesmo experimento sobre a pilha 5G NR completa do 5G-LENA (CTTC): PHY com canal 3GPP, MAC com escalonador proporcional justo, RLC, PDCP, RRC com relatórios de medida, handover pela interface X2 e núcleo EPC. Ocupação de PRBs, SINR, vazão, handovers e falhas de enlace deixam de ser fórmulas e passam a ser medidos na própria pilha.

O que é igual ao nori-cmf.cc, de propósito, para que xApps, Conflict Manager e scripts funcionem sem nenhuma mudança:

- a geometria: fileiras de 3-4-5-4-3 estações base, ISD de 1200 m, células numeradas de 1 a 19 na mesma ordem;
- os nós E2: um por célula, com as funções RAN KPM (200) e RIC Control (300), os mesmos nomes de medida KPM e os mesmos IDs de parâmetro RAN (1 CIO, 2 histerese, 3 TTT, em mili-unidades);
- o reporte ao Conflict Manager (--cmUrl): eventos de handover e RLF, amostras por célula e dados de PM, em http ou em https com mTLS.

Arquitetura de uma rodada com a RIC:

```text
   ns-3 (este programa)                 Near-RT RIC (Kubernetes)
   +-----------------------------+      +-----------------------------+
   | 19 gNBs 5G-LENA + 1 EPC     |      |                             |
   | NoriA3CioHandoverAlgorithm  |  E2  | e2term <-> rtmgr <-> xApps  |
   | 19 E2Termination (e2sim) ---+------+--> MRO, MLB, ML             |
   |                             |      |        |  RIC Control       |
   | CmReporter (thread) --------+ REST |        v                    |
   +-----------------------------+------+--> Conflict Manager         |
                                        +-----------------------------+
```

Os xApps recebem indicações KPM, decidem e mandam RIC Control Requests ao Conflict Manager, que detecta e resolve conflitos e repassa as decisões aceitas ao nó E2. Este programa aplica toda RIC Control que chega, sem noção de conflito; a mitigação é papel exclusivo do CM.

Os resultados não são comparáveis valor a valor com os CSVs do artigo de referência: este cenário valida o comportamento do laço RIC/CM num modelo de RAN mais realista, em escala reduzida.

DESEMPENHO. A pilha completa não acompanha o tempo real nesta escala. Medido com 2 s simulados, sem tráfego e canal TwoRay: 1 UE roda a 0,52x do tempo real, 19 UEs a 0,19x e 60 UEs a 0,04x; o canal ThreeGpp é cerca de 4x mais lento. Com tráfego: 38 UEs a cerca de 0,04x, 19 UEs a cerca de 0,08x. O custo cresce com o número de gNBs (todo gNB processa todo slot, mesmo vazio) e com o produto UEs x gNBs (cada UE recebe sinal e interferência de todas as células). Com E2, o simulador de tempo real roda atrasado (modo BestEffort): a RIC recebe as indicações KPM mais espaçadas em tempo de relógio, e as RIC Control são aplicadas no instante simulado em que chegam; nenhum evento se perde. Use poucos UEs (padrão 38, 2 por célula) e tempos curtos. Com 380 UEs, a conexão simultânea de todos falha no RRC do 5G-LENA (RNTI 0 em nr-rrc-protocol-ideal.cc).

HANDOVER. O NrHelper do 5G-LENA 3.3 guarda o tipo do algoritmo de handover mas nunca o instancia, e o A3 nativo do LTE fixa histerese e TTT nos UEs, o que impediria mudá-los por RIC Control. Aqui cada gNB recebe um NoriA3CioHandoverAlgorithm, ligado à mão ao RRC. Os UEs reportam o RSRP da servidora e das vizinhas a cada 120 ms (evento A3 com offset de -15 dB, repetido), e o gNB avalia o A3 com os valores atuais da célula: Mn + CIOn > Ms + CIOs + Hys durante o TTT, a mesma regra do nori-cmf.cc. O TTT tem resolução de 120 ms, o intervalo dos relatórios.

DUPLEXAÇÃO. TDD com o padrão DL|DL|DL|UL|UL|... (--tddPattern). Com o padrão do 5G-LENA (F|F|..., slots flexíveis), o UE half-duplex recebe, durante um handover, ordem de transmitir controle de subida enquanto recebe dados, e a simulação aborta ("Cannot TX while RX"). FDD com duas partes de banda também falha, no RRC (reconfiguração fora de ordem com 19 células).

KPIs, por período de --kpiPeriod:

- ocupação de PRBs: elementos de recurso de dados usados sobre os disponíveis (trace SlotDataStats da PHY), em porcentagem (RRU.PrbUsedDl de 0 a 100, com RRU.PrbAvailDl = 100, a escala do nori-cmf). O denominador inclui os slots de subida; com tráfego só de descida e o padrão TDD padrão (6 slots DL em 10), a ocupação satura perto de 60 %;
- satisfação do UE: bytes recebidos sobre bytes oferecidos pela aplicação no período, para os UEs conectados com sessão ativa;
- handovers (HandoverStart), ping-pongs (volta à célula anterior em até --pingPongPeriod) e RLFs (RadioLinkFailure), atribuídos à célula de origem.

Não há controle de admissão, e por isso não há bloqueio de chamada (cb).

Saídas em --outputDir: ho.csv, pp.csv, rlf.csv, kpi.csv (uma linha por célula e período, com os parâmetros de handover em vigor) e summary.txt.

Uso:

```text
  ./ns3 run "nori-cmf-5gLena --useE2=0 --simTime=60"
  ./ns3 run "nori-cmf-5gLena --ipE2TermRic=10.244.0.7 --cmUrl=http://10.96.0.10:8080"
  mTLS: --cmUrl=https://<ip>:8445 --cmTlsCert=... --cmTlsKey=... --cmTlsCa=...
        --cmTlsServerName=service-ricplt-conflictmgr-http.ricplt
```

## <a id="opcoes"></a>Opções de linha de comando

Extraídas das chamadas `cmd.AddValue` de `main()`; as descrições são as do `--help`. Os valores padrão estão em `LenaConfig`.

| Opção | Descrição | Campo |
|---|---|---|
| `--simTime` | Tempo simulado [s] | `cfg.simTime` |
| `--warmupTime` | Descartado das médias finais [s] | `cfg.warmupTime` |
| `--kpiPeriod` | Período de KPIs e de reporte ao CM [s] | `cfg.kpiPeriod` |
| `--rngRun` | Execução do gerador aleatório | `cfg.rngRun` |
| `--outputDir` | Diretório dos CSVs | `cfg.outputDir` |
| `--nUe` | Número de UEs (38 = 2 por célula) | `cfg.nUe` |
| `--isd` | Distância entre sítios [m] | `cfg.isd` |
| `--frequency` | Frequência central [Hz] | `cfg.frequency` |
| `--bandwidth` | Largura de banda [Hz] | `cfg.bandwidth` |
| `--numerology` | Numerologia NR | `cfg.numerology` |
| `--txPower` | Potência do gNB [dBm] | `cfg.txPowerDbm` |
| `--channelModel` | TwoRay (rápido), ThreeGpp ou NYU | `cfg.channelModel` |
| `--tddPattern` | Padrão TDD dos slots (sem S/F: ver o cabeçalho) | `cfg.tddPattern` |
| `--scenario` | Cenário 3GPP (UMa, UMi, RMa...) | `cfg.scenario` |
| `--shadowing` | Sombreamento no pathloss | `cfg.shadowing` |
| `--traffic` | Tráfego DL | `cfg.traffic` |
| `--defaultCio` | CIO inicial [dB] | `cfg.defaultCio` |
| `--defaultHysteresis` | Histerese inicial [dB] | `cfg.defaultHysteresis` |
| `--defaultTtt` | TTT inicial [s] | `cfg.defaultTtt` |
| `--pingPongPeriod` | Janela de ping-pong [s] | `cfg.pingPongPeriod` |
| `--useE2` | Conecta as células à Near-RT RIC | `cfg.useE2` |
| `--ipE2TermRic` | IP do e2term | `cfg.ricIp` |
| `--e2StartSpacing` | Intervalo entre as conexões E2 [ms] | `cfg.e2StartSpacingMs` |
| `--cmUrl` | REST do Conflict Manager (http:// ou https://) | `cfg.cmUrl` |
| `--cmTlsCert` | https: certificado do cliente (PEM) | `cfg.cmTlsCert` |
| `--cmTlsKey` | https: chave do cliente (PEM) | `cfg.cmTlsKey` |
| `--cmTlsCa` | https: CA do certificado do CM (PEM) | `cfg.cmTlsCa` |
| `--cmTlsServerName` | https: nome no certificado do CM | `cfg.cmTlsServerName` |
| `--cmPmData` | Também envia PM data por célula ao CM | `cfg.cmPmData` |
| `--progressEvery` | Intervalo do progresso [s simulados] | `cfg.progressEvery` |

## <a id="declaracoes"></a>Declarações

### <a id="Constantes-do-cenario"></a>Constantes do cenário

Valores que precisam coincidir com o nori-cmf.cc e com os xApps: mudá-los aqui quebra a compatibilidade com o MRO, o MLB e o Conflict Manager.

#### <a id="N_BS"></a>N_BS

Número de estações base (fileiras de 3-4-5-4-3), como no nori-cmf.cc. O Conflict Manager espera as 19 células na configuração de resultados.

```cpp
constexpr uint32_t N_BS = 19;
```

#### <a id="PRB_SCALE"></a>PRB_SCALE

Escala da ocupação reportada (porcentagem), a mesma do nori-cmf.cc: os limiares do MLB foram calibrados para RRU.PrbUsedDl de 0 a 100, com RRU.PrbAvailDl fixo em 100, qualquer que seja a grade real de PRBs da PHY.

```cpp
constexpr uint32_t PRB_SCALE = 100;
```

#### <a id="PLMN_ID"></a>PLMN_ID

PLMN anunciada pelos nós E2 (cabeçalho KPM e relatório de recursos).

```cpp
const std::string PLMN_ID = "111";
```

#### <a id="RAN_FUNCTION_KPM"></a>RAN_FUNCTION_KPM

ID da função RAN do service model KPM, o mesmo que os xApps subscrevem.

```cpp
constexpr long RAN_FUNCTION_KPM = 200;
```

#### <a id="RAN_FUNCTION_RC"></a>RAN_FUNCTION_RC

ID da função RAN do service model RIC Control (E2SM-RC).

```cpp
constexpr long RAN_FUNCTION_RC = 300;
```

### <a id="Estado-de-handover-compartilhado"></a>Estado de handover compartilhado

Os parâmetros de handover de cada célula ficam numa tabela global porque dois lados precisam deles: a simulação os escreve quando chega uma RIC Control, e os algoritmos de handover dos 19 gNBs os leem a cada relatório de medida. O A3 da célula servidora usa também o CIO das vizinhas, então um algoritmo lê parâmetros de outras células. Todo acesso acontece na thread do simulador (as RIC Control chegam por ScheduleWithContext), por isso a tabela dispensa trava.

#### <a id="CellHoParams"></a>struct CellHoParams

Parâmetros de handover de uma célula, alteráveis em tempo de execução por RIC Control. Os valores iniciais vêm de --defaultCio, --defaultHysteresis e --defaultTtt.

```cpp
struct CellHoParams
{
    double cioDb{0.0};        //!< Cell Individual Offset [dB], escrito pelo MLB
    double hysteresisDb{1.0}; //!< histerese do A3 [dB], escrita pelo MRO
    double tttS{0.08};        //!< Time-To-Trigger [s], escrito pelo MRO
};
```

#### <a id="g_cellParams"></a>g_cellParams

Parâmetros por cellId do 5G-LENA (não pelo id 1..19 da grade), a chave que o RRC usa nos relatórios de medida.

```cpp
std::map<uint16_t, CellHoParams> g_cellParams;
```

#### <a id="g_hoTriggered"></a>g_hoTriggered

Handovers disparados pelos algoritmos (TriggerHandover). Comparado com os HandoverStart vistos nos UEs, mostra se algum pedido se perdeu no caminho X2 (preparação recusada, por exemplo).

```cpp
uint64_t g_hoTriggered = 0;
```

### <a id="Cliente-REST-do-Conflict-Manager"></a>Cliente REST do Conflict Manager

Copiado do nori-cmf.cc (CmTlsConfig, CmReporter, JsonNum, WallClockRfc3339); mudanças devem ser feitas nos dois arquivos. O cliente é deliberadamente mínimo, com sockets POSIX e OpenSSL, para não acrescentar dependências ao ns-3: uma conexão por requisição (Connection: close), sem keep-alive nem chunked encoding, o que basta para algumas dezenas de POSTs por segundo.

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

Modelo de threads: Post() é chamado pela thread do simulador e só enfileira (custo de uma cópia de string sob trava); Worker() consome a fila numa thread própria. A fila é limitada a MAX_QUEUE requisições: se o CM ficar inacessível, o excedente é descartado e contado em Failed(), em vez de a memória crescer sem limite.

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
        // Os caminhos são fixos (/ric/v1/cmf/...): a URL só pode ter host e
        // porta.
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
        // O contexto TLS é preparado aqui, antes da simulação: um certificado
        // ilegível aborta já na partida, e não no primeiro envio.
        if (m_tls && !InitTls(tls, error))
        {
            return false;
        }
        m_running = true;
        m_worker = std::thread(&CmReporter::Worker, this);
        return true;
    }

    /// Verdadeiro entre Start() e Stop(): a simulação só monta os documentos
    /// JSON quando há para quem enviá-los.
    bool Enabled() const
    {
        return m_running;
    }

    /// Enfileira um POST de body em path. Não bloqueia: retorna antes de
    /// qualquer acesso à rede. Com a fila cheia, descarta e conta.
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

    /// Requisições aceitas pelo CM (HTTP 200).
    uint64_t Sent() const
    {
        return m_sent;
    }

    /// Requisições perdidas: recusadas pelo CM, sem resposta após três
    /// tentativas ou descartadas com a fila cheia.
    uint64_t Failed() const
    {
        return m_failed + m_dropped;
    }

  private:
    /// Limite da fila: mais de uma hora de reporte com 19 células (até 21
    /// POSTs por período de 1 s).
    static constexpr size_t MAX_QUEUE = 100000;

    /// Laço da thread de trabalho. Política de reenvio: até três tentativas
    /// com espera crescente (200, 400 ms) para falhas de rede e respostas
    /// 5xx; nenhuma nova tentativa para 4xx, porque a própria requisição
    /// está errada (JSON inválido, cliente sem autorização) e repeti-la não
    /// mudaria a resposta. Ao parar, a fila é esvaziada antes de sair.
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
    /// Mensagem de erro com o motivo da fila de erros do OpenSSL, que é
    /// esvaziada em seguida para não contaminar a próxima chamada.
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
    /// O contexto é compartilhado por todas as conexões; cada POST cria só a
    /// sessão (SSL*).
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
        // O CM em modo enforce só aceita TLS 1.3 (O-RAN WG11).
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
        // Verifica a cadeia do servidor; o nome é verificado por sessão, em
        // Send() (SSL_set1_host).
        SSL_CTX_set_verify(m_ctx, SSL_VERIFY_PEER, nullptr);
        return true;
#else
        (void)tls;
        error = "https needs OpenSSL: install libssl-dev and rebuild nori-cmf";
        return false;
#endif
    }

    /// Um POST HTTP/1.1; preenche o código de status (0 quando não há resposta).
    /// Retorna falso só em erro de transporte (DNS, conexão, TLS, envio);
    /// um HTTP 4xx ou 5xx retorna verdadeiro com o status e o início do
    /// corpo da resposta em error.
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
        // Tenta cada endereço resolvido (IPv4 e IPv6) até um conectar. Os
        // timeouts de 5 s limitam quanto a thread de trabalho pode ficar
        // presa num CM que aceita a conexão mas não responde.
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

        // Handshake TLS sobre o socket já conectado: SNI e verificação do
        // nome do servidor (SSL_set1_host) com --cmTlsServerName, que pode
        // diferir do host da URL quando se conecta por IP de serviço.
        // write/read/finish escondem a diferença entre TLS e texto claro.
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

        // MSG_NOSIGNAL: um CM que fecha a conexão no meio do envio não pode
        // derrubar o processo com SIGPIPE.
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

        // Com Connection: close, a resposta termina quando o servidor fecha
        // a conexão. Lê no máximo 64 KiB: só interessam o status e o começo
        // do corpo (mensagem de erro do CM).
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

    std::string m_host;       //!< host da URL (nome ou IP)
    std::string m_port;       //!< porta da URL (padrão 80 ou 443)
    bool m_tls{false};        //!< https://
    std::string m_serverName; //!< nome verificado no certificado do CM
#if NORI_CM_TLS
    SSL_CTX* m_ctx{nullptr}; //!< contexto TLS compartilhado pelas conexões
#endif
    std::thread m_worker;        //!< thread de envio
    std::mutex m_mutex;          //!< protege m_queue e m_stopping
    std::condition_variable m_cv; //!< acorda o Worker
    std::deque<std::pair<std::string, std::string>> m_queue; //!< (caminho, corpo)
    bool m_stopping{false};                                  //!< Stop() pedido
    bool m_running{false};                                   //!< entre Start() e Stop()
    std::atomic<uint64_t> m_sent{0};                         //!< HTTP 200
    std::atomic<uint64_t> m_failed{0};  //!< recusadas ou sem resposta
    std::atomic<uint64_t> m_dropped{0}; //!< descartadas com a fila cheia
};
```

#### <a id="JsonNum"></a>JsonNum()

Número JSON com precisão de ida e volta (o CM o reescreve com a representação mais curta, como o repr() do Python).

```cpp
std::string
JsonNum(double v)
```

#### <a id="WallClockRfc3339"></a>WallClockRfc3339()

Hora de relógio UTC, RFC 3339 com milissegundos (timestamp dos dados de PM). É o relógio de parede, não o simulado: o CM correlaciona os dados de PM com as decisões dos xApps, que têm carimbo de tempo real.

```cpp
std::string
WallClockRfc3339()
```

### <a id="Algoritmo-de-handover-A3-com-CIO"></a>Algoritmo de handover A3 com CIO

No 5G-LENA, como no módulo LTE do qual herda o RRC, o algoritmo de handover é um objeto do gNB que conversa com o RRC por um par de SAPs (Service Access Points): o RRC oferece NrHandoverManagementSapUser (configurar medidas nos UEs, disparar um handover) e consome NrHandoverManagementSapProvider (receber os relatórios de medida). O algoritmo fica entre os dois: o RRC entrega cada relatório, e o algoritmo decide se e para onde o UE deve ir.

A divisão de trabalho escolhida é a de um gNB "inteligente": o UE só mede e reporta, e toda a regra do evento A3 (TS 38.331, 5.5.4.4) é avaliada no gNB com os parâmetros atuais da célula. Isso permite que uma RIC Control mude CIO, histerese e TTT a qualquer momento, sem reconfigurar o RRC dos UEs.

#### <a id="NoriA3CioHandoverAlgorithm"></a>class NoriA3CioHandoverAlgorithm

A3 avaliado no gNB com CIO, histerese e TTT da célula, lidos a cada relatório de medida (podem mudar durante a simulação).

Condição de entrada, com M em dBm e os demais termos em dB:

```text
    Mn + CIOn > Ms + CIOs + Hys
```

onde Ms é o RSRP da servidora, Mn o da melhor vizinha, CIOs e CIOn os offsets individuais das duas células e Hys a histerese da servidora. Os termos Ofn, Ofs (offsets de frequência) e Off (offset do A3) da norma são zero: todas as células estão na mesma portadora. Se a condição vale para a mesma vizinha durante o TTT da servidora, o algoritmo pede o handover ao RRC, que segue o procedimento X2 normal (Handover Request, Ack, RRCReconfiguration, Path Switch).

O TTT é avaliado na chegada dos relatórios (a cada 120 ms), então um TTT configurado de 80 ms equivale, na prática, a dois relatórios seguidos.

```cpp
class NoriA3CioHandoverAlgorithm : public NrHandoverAlgorithm
{
  public:
    /// Cria o SAP provider que o RRC usará para entregar os relatórios.
    NoriA3CioHandoverAlgorithm();
    ~NoriA3CioHandoverAlgorithm() override;
    /// Registro no sistema de tipos do ns-3 (ns3::NoriA3CioHandoverAlgorithm).
    static TypeId GetTypeId();

    /// Recebe o SAP do RRC (configurar medidas, disparar handovers).
    void SetNrHandoverManagementSapUser(NrHandoverManagementSapUser* s) override;
    /// Entrega ao RRC o SAP pelo qual ele chama DoReportUeMeas().
    NrHandoverManagementSapProvider* GetNrHandoverManagementSapProvider() override;

    /// Célula servida por este gNB.
    void SetCellId(uint16_t cellId)
    {
        m_cellId = cellId;
    }

    friend class MemberNrHandoverManagementSapProvider<NoriA3CioHandoverAlgorithm>;

  protected:
    /// Configura nos UEs o relatório periódico de medidas usado pelo A3.
    /// Precisa rodar antes de qualquer UE conectar, porque o RRC só envia a
    /// configuração de medidas na conexão (e no handover).
    void DoInitialize() override;
    /// Libera o SAP provider.
    void DoDispose() override;
    /// Avalia o A3 a cada relatório de medida de um UE desta célula.
    void DoReportUeMeas(uint16_t rnti, NrRrcSap::MeasResults measResults) override;

  private:
    /// Candidata ao A3 de um UE e desde quando a condição vale.
    struct Pending
    {
        uint16_t target{0}; //!< cellId da vizinha que satisfaz o A3
        Time since;         //!< início da contagem do TTT
    };

    uint16_t m_cellId{0};                  //!< cellId do 5G-LENA desta célula
    std::vector<uint8_t> m_measIds;        //!< measIds configurados por este algoritmo
    std::map<uint16_t, Pending> m_pending; //!< por RNTI
    NrHandoverManagementSapUser* m_sapUser{nullptr};         //!< RRC (configurar, disparar)
    NrHandoverManagementSapProvider* m_sapProvider{nullptr}; //!< oferecido ao RRC
};
```

#### <a id="NoriA3CioHandoverAlgorithm::NoriA3CioHandoverAlgorithm"></a>NoriA3CioHandoverAlgorithm::NoriA3CioHandoverAlgorithm()

Cria o SAP provider que o RRC usará para entregar os relatórios.

```cpp
NoriA3CioHandoverAlgorithm::NoriA3CioHandoverAlgorithm()
```

#### <a id="NoriA3CioHandoverAlgorithm::GetTypeId"></a>NoriA3CioHandoverAlgorithm::GetTypeId()

Registro no sistema de tipos do ns-3 (ns3::NoriA3CioHandoverAlgorithm).

```cpp
TypeId
NoriA3CioHandoverAlgorithm::GetTypeId()
```

#### <a id="NoriA3CioHandoverAlgorithm::SetNrHandoverManagementSapUser"></a>NoriA3CioHandoverAlgorithm::SetNrHandoverManagementSapUser()

Recebe o SAP do RRC (configurar medidas, disparar handovers).

```cpp
void
NoriA3CioHandoverAlgorithm::SetNrHandoverManagementSapUser(NrHandoverManagementSapUser* s)
```

#### <a id="NoriA3CioHandoverAlgorithm::GetNrHandoverManagementSapProvider"></a>NoriA3CioHandoverAlgorithm::GetNrHandoverManagementSapProvider()

Entrega ao RRC o SAP pelo qual ele chama DoReportUeMeas().

```cpp
NrHandoverManagementSapProvider*
NoriA3CioHandoverAlgorithm::GetNrHandoverManagementSapProvider()
```

#### <a id="NoriA3CioHandoverAlgorithm::DoInitialize"></a>NoriA3CioHandoverAlgorithm::DoInitialize()

Configura nos UEs o relatório periódico de medidas usado pelo A3. Precisa rodar antes de qualquer UE conectar, porque o RRC só envia a configuração de medidas na conexão (e no handover).

```cpp
void
NoriA3CioHandoverAlgorithm::DoInitialize()
```

#### <a id="NoriA3CioHandoverAlgorithm::DoDispose"></a>NoriA3CioHandoverAlgorithm::DoDispose()

Libera o SAP provider.

```cpp
void
NoriA3CioHandoverAlgorithm::DoDispose()
```

#### <a id="NoriA3CioHandoverAlgorithm::DoReportUeMeas"></a>NoriA3CioHandoverAlgorithm::DoReportUeMeas()

Avalia o A3 a cada relatório de medida de um UE desta célula.

```cpp
void
NoriA3CioHandoverAlgorithm::DoReportUeMeas(uint16_t rnti, NrRrcSap::MeasResults mr)
```

### <a id="Configuracao-e-modelo-de-dados"></a>Configuração e modelo de dados

LenaConfig reúne as opções de linha de comando. Cell e Ue guardam o estado que a simulação acumula entre dois períodos de KPI: contadores que os traces da pilha incrementam e CollectKpis() zera.

#### <a id="LenaConfig"></a>struct LenaConfig

Configuração do cenário (linha de comando). Os nomes das opções estão em main(); os padrões abaixo reproduzem o nori-cmf.cc onde faz sentido.

```cpp
struct LenaConfig
{
    double simTime{120.0};   //!< tempo simulado [s]
    double warmupTime{20.0}; //!< descartado das médias do resumo [s]
    double kpiPeriod{1.0};   //!< período de KPIs e de reporte ao CM [s]
    uint32_t rngRun{1};      //!< execução do gerador (sementes independentes)
    std::string outputDir{"cmf-5glena-output"}; //!< diretório dos CSVs
    uint32_t nUe{38};                           //!< UEs (2 por célula)
    double isd{1200.0};                         //!< distância entre sítios [m]
    double frequency{2.1e9};                    //!< frequência central [Hz]
    double bandwidth{20e6};                     //!< largura de banda [Hz]
    uint16_t numerology{0};                     //!< numerologia NR (0: 15 kHz)
    double txPowerDbm{46.0};                    //!< potência do gNB [dBm]
    double bsHeight{25.0};                      //!< altura do gNB [m] (UMa)
    double ueHeight{1.5};                       //!< altura do UE [m]
    std::string channelModel{"TwoRay"};         //!< TwoRay, ThreeGpp ou NYU
    /// Padrão TDD só com slots DL e UL: nenhum slot mistura dados de descida
    /// com controle de subida (os slots S e F misturam), e o UE half-duplex
    /// não recebe ordem de transmitir enquanto recebe, mesmo de duas células
    /// durante um handover ("Cannot TX while RX" com o padrão F|F|...).
    std::string tddPattern{"DL|DL|DL|UL|UL|DL|DL|DL|UL|UL|"};
    std::string scenario{"UMa"};  //!< cenário 3GPP do pathloss (TR 38.901)
    bool shadowing{true};         //!< sombreamento log-normal no pathloss
    double pedestrianShare{0.8};  //!< fração de UEs pedestres
    double pedestrianSpeed{5.0};  //!< velocidade dos pedestres [m/s]
    double vehicleSpeed{25.0};    //!< velocidade dos veículos [m/s]
    bool traffic{true};           //!< tráfego de descida (OnOff UDP)
    double defaultCio{0.0};       //!< CIO inicial de todas as células [dB]
    double defaultHysteresis{1.0}; //!< histerese inicial [dB]
    double defaultTtt{0.08};       //!< TTT inicial [s]
    double pingPongPeriod{10.0};   //!< janela de detecção de ping-pong [s]
    /// Janela das contagens de HO, ping-pong e RLF enviadas ao MRO nas
    /// indicações KPM [s]. A mesma do nori-cmf.cc; sem opção de linha de
    /// comando, porque precisa casar com a janela configurada no xApp.
    double mroWindow{240.0};
    bool useE2{true};                    //!< conecta as células à Near-RT RIC
    std::string ricIp{"10.244.0.108"};   //!< IP do e2term (pod, não serviço)
    uint16_t ricPort{36422};             //!< porta SCTP do E2 (padrão O-RAN)
    uint16_t e2LocalPort{38470};         //!< base das portas locais (+ id da célula)
    uint32_t e2StartSpacingMs{500};      //!< intervalo entre as conexões E2 [ms]
    double e2Periodicity{1.0};           //!< período das indicações KPM [s]
    std::string cmUrl;                   //!< REST do CM; vazio: sem reporte
    std::string cmTlsCert;               //!< https: certificado do cliente
    std::string cmTlsKey;                //!< https: chave do cliente
    std::string cmTlsCa;                 //!< https: CA do certificado do CM
    std::string cmTlsServerName;         //!< https: nome no certificado do CM
    bool cmPmData{true};                 //!< também envia PM data (ImCD1)
    double progressEvery{10.0};          //!< intervalo do progresso [s simulados]
};
```

#### <a id="ControlDecision"></a>struct ControlDecision

Parâmetro RAN de uma RIC Control (IDs do nori-cmf.cc).

```cpp
struct ControlDecision
{
    uint16_t cellId{0}; //!< id da célula na grade (1..19)
    int parameter{0}; //!< 1 CIO, 2 histerese, 3 TTT
    double value{0.0}; //!< em dB ou em s (já convertido das mili-unidades)
};
```

#### <a id="Cell"></a>struct Cell

Uma célula: dispositivo, contadores do período, janelas do MRO e estado E2.

Cada célula tem dois identificadores. O id (1..19) é a posição na grade: é o que os xApps, o CM e os CSVs conhecem. O nrCellId é o atribuído pelo 5G-LENA, usado pelo RRC, pelos relatórios de medida e pelos traces; não é consecutivo (o gNB 1 recebe o cellId 3, por exemplo). A conversão é feita por CmfLenaSimulation::CellById() e por m_cells[id - 1].

```cpp
struct Cell
{
    uint16_t id{0};       //!< posição na grade (1..19): nó E2, CM e CSVs
    uint16_t nrCellId{0}; //!< cellId do 5G-LENA (RRC, handover, traces)
    Ptr<NrGnbNetDevice> dev; //!< dispositivo NR do gNB
    Vector pos;              //!< posição do gNB [m]
    uint64_t usedRe{0};  //!< REs de dados usados no período
    uint64_t availRe{0}; //!< REs disponíveis no período
    uint32_t prbUsed{0}; //!< ocupação do último período, 0..PRB_SCALE
    std::deque<double> hoWindow;  //!< instantes dos handovers de saída (janela do MRO)
    std::deque<double> ppWindow;  //!< instantes dos ping-pongs de saída
    std::deque<double> rlfWindow; //!< instantes das falhas de enlace
    uint64_t hoTotal{0};  //!< handovers de saída na rodada
    uint64_t ppTotal{0};  //!< ping-pongs na rodada
    uint64_t rlfTotal{0}; //!< RLFs na rodada
    Ptr<E2Termination> e2Term; //!< nó E2 desta célula (nulo sem --useE2)
    bool e2Subscribed{false};  //!< já há subscrição KPM: indicações correndo
    /// Subscrições KPM ativas, por actionId: cada xApp subscrito recebe a
    /// sua cópia de cada indicação.
    std::map<uint8_t, E2Termination::RicSubscriptionRequest_rval_s> e2Subs;
};
```

#### <a id="Ue"></a>struct Ue

Um UE: dispositivo, tráfego do período e histórico de handover.

```cpp
struct Ue
{
    uint32_t id{0};       //!< 1..nUe, o "user" dos CSVs e dos eventos do CM
    Ptr<Node> node;       //!< nó (mobilidade, pilha IP)
    Ptr<NrUeNetDevice> dev; //!< dispositivo NR (RRC, PHY, IMSI)
    uint64_t txBytes{0}; //!< oferecidos pela aplicação no período
    uint64_t rxBytes{0}; //!< recebidos no período
    double sinrDb{std::numeric_limits<double>::quiet_NaN()}; //!< SINR do último DL CTRL [dB]
    int32_t previousCell{-1}; //!< célula de origem do último handover (ping-pong)
    double lastHoTime{-1e9};  //!< instante do último handover [s]
    double satisfaction{0.0}; //!< satisfação do último período, 0..1
    bool active{false};       //!< conectado e com tráfego oferecido no período
    int32_t cellIdx{-1}; //!< servidora no último período (-1: sem conexão)
};
```

### <a id="Simulacao"></a>Simulação

CmfLenaSimulation monta a rede, liga os traces da pilha e conduz três laços periódicos, todos na thread do simulador:

```text
  CollectKpis       a cada --kpiPeriod: fecha o período, escreve kpi.csv e
                    reporta ao CM;
  SendKpmIndication a cada --e2Periodicity, por célula subscrita;
  Progress          a cada --progressEvery: uma linha no terminal.
```

Há outras duas fontes de eventos, fora da thread do simulador: as threads do e2sim, que entregam subscrições e RIC Control, e a thread do CmReporter. As do e2sim nunca tocam o estado diretamente: agendam o trabalho com Simulator::ScheduleWithContext, que o RealtimeSimulatorImpl aceita de outras threads.

#### <a id="CmfLenaSimulation"></a>class CmfLenaSimulation

O cenário completo: rede, traces, KPIs, E2 e reporte ao CM.

```cpp
class CmfLenaSimulation
{
  public:
    explicit CmfLenaSimulation(const LenaConfig& cfg)
        : m_cfg(cfg)
    {
    }

    /// Monta tudo antes de Simulator::Run(): rede, arquivos, traces, cliente
    /// do CM, nós E2 (que já conectam à RIC) e os laços periódicos.
    void Setup();
    /// Roda a simulação, esvazia o reporte ao CM e escreve o resumo.
    void Run();

  private:
    /// Gera a grade, os UEs com mobilidade, a pilha NR com os algoritmos de
    /// handover, o EPC, a rede IP e o tráfego de descida.
    void BuildNetwork();
    /// Liga os traces de PHY e RRC aos métodos On*().
    void ConnectTraces();
    /// Cria --outputDir e os CSVs com os cabeçalhos.
    void OpenFiles();
    /// Cria um nó E2 por célula e o conecta ao e2term.
    void SetupE2Terminations();

    /// Trace SlotDataStats da PHY do gNB, uma vez por slot: acumula os REs
    /// de dados usados e disponíveis da célula.
    void OnSlot(const SfnSf&,
                uint32_t,
                uint32_t usedReg,
                uint32_t,
                uint32_t availRb,
                uint32_t availSym,
                uint16_t,
                uint16_t cellId);
    /// Trace HandoverStart do RRC do UE: registra o handover (ho.csv, CM),
    /// detecta ping-pong e conta na célula de origem.
    void OnHandoverStart(uint64_t imsi, uint16_t cellId, uint16_t rnti, uint16_t target);
    /// Trace HandoverEndOk: o UE completou o acesso à célula de destino.
    void OnHandoverEndOk(uint64_t imsi, uint16_t cellId, uint16_t rnti);
    /// Trace HandoverEndError: o acesso à célula de destino falhou.
    void OnHandoverEndError(uint64_t imsi, uint16_t cellId, uint16_t rnti);
    /// Trace RadioLinkFailure: registra a falha de enlace (rlf.csv, CM).
    void OnRlf(uint64_t imsi, uint16_t cellId, uint16_t rnti);

    /// Fecha o período de KPIs: satisfação por UE e por célula, ocupação de
    /// PRBs, kpi.csv, médias do resumo e reporte ao CM.
    void CollectKpis();
    /// Imprime o progresso e a razão entre tempo simulado e real.
    void Progress();
    /// Envia ao CM os eventos acumulados, a amostra do período e os dados de
    /// PM por célula.
    void ReportToCm();
    /// Acumula um evento (objeto JSON) para o próximo envio em lote.
    void AddCmEvent(const std::string& json);
    /// Envia os eventos acumulados num único POST.
    void FlushCmEvents();
    /// Escreve summary.txt e o repete no terminal.
    void WriteSummary();

    /// Callback de subscrição KPM do e2sim (thread do e2sim).
    void KpmSubscriptionCallback(uint32_t idx, E2AP_PDU_t* pdu);
    /// Registra a subscrição e inicia as indicações (thread do simulador).
    void AddKpmSubscription(uint32_t idx, E2Termination::RicSubscriptionRequest_rval_s params);
    /// Monta e envia uma indicação KPM a cada subscrição da célula.
    void SendKpmIndication(uint32_t idx);
    /// Callback de RIC Control do e2sim (thread do e2sim): decodifica os
    /// parâmetros RAN e agenda a aplicação.
    void RicControlCallback(uint32_t idx, E2AP_PDU_t* pdu);
    /// Aplica um parâmetro RAN à célula (thread do simulador).
    void ApplyDecision(ControlDecision d);

    /// Tempo simulado atual [s].
    double Now() const
    {
        return Simulator::Now().GetSeconds();
    }

    /// Descarta da janela os instantes mais antigos que --mroWindow.
    void PruneWindow(std::deque<double>& w, double now) const
    {
        while (!w.empty() && w.front() < now - m_cfg.mroWindow)
        {
            w.pop_front();
        }
    }

    /// Célula pelo cellId do 5G-LENA.
    Cell* CellById(uint16_t nrCellId)
    {
        auto it = m_cellByNr.find(nrCellId);
        return it == m_cellByNr.end() ? nullptr : &m_cells[it->second];
    }

    /// UE pelo IMSI, a chave dos traces de RRC.
    Ue* UeByImsi(uint64_t imsi)
    {
        auto it = m_ueByImsi.find(imsi);
        return it == m_ueByImsi.end() ? nullptr : &m_ues[it->second];
    }

    /// Posição atual do UE [m].
    Vector Position(const Ue& ue) const
    {
        return ue.node->GetObject<MobilityModel>()->GetPosition();
    }

    LenaConfig m_cfg;                       //!< configuração da rodada
    std::vector<Cell> m_cells;              //!< células na ordem da grade
    std::map<uint16_t, size_t> m_cellByNr; //!< cellId do 5G-LENA -> índice
    std::vector<Ue> m_ues;                  //!< UEs na ordem de criação
    std::map<uint64_t, size_t> m_ueByImsi;  //!< IMSI -> índice
    NodeContainer m_gnbNodes;               //!< nós dos gNBs
    NodeContainer m_ueNodes;                //!< nós dos UEs
    Ptr<NrHelper> m_nr;                     //!< helper do 5G-LENA
    Ptr<NrPointToPointEpcHelper> m_epc;     //!< núcleo EPC (PGW, SGW, MME)
    std::vector<Ptr<NoriA3CioHandoverAlgorithm>> m_hoAlgos; //!< mantém os algoritmos vivos

    CmReporter m_cm;          //!< cliente REST do CM
    std::string m_cmEvents;   //!< eventos acumulados, separados por vírgula
    uint64_t m_pmEventId{0};  //!< contador dos ids "PerfNNNNNNNN" do PM data

    std::ofstream m_hoFile;  //!< ho.csv
    std::ofstream m_ppFile;  //!< pp.csv
    std::ofstream m_rlfFile; //!< rlf.csv
    std::ofstream m_kpiFile; //!< kpi.csv

    uint64_t m_hoStart{0};       //!< handovers iniciados (todos os UEs)
    uint64_t m_hoOk{0};          //!< handovers concluídos
    uint64_t m_hoError{0};       //!< handovers que falharam
    uint64_t m_pingPongs{0};     //!< ping-pongs
    uint64_t m_rlfs{0};          //!< falhas de enlace
    double m_satisAcc{0.0};      //!< soma das satisfações médias após o aquecimento
    uint64_t m_satisSamples{0};  //!< períodos somados em m_satisAcc
    double m_utilAcc{0.0};       //!< soma das ocupações médias após o aquecimento
    uint64_t m_utilSamples{0};   //!< períodos somados em m_utilAcc
    std::chrono::steady_clock::time_point m_wallStart; //!< início de Run() em tempo real
};
```

### <a id="Construcao-da-rede"></a>Construção da rede

A ordem em Setup() importa: os algoritmos de handover são inicializados dentro de BuildNetwork(), antes de os UEs conectarem; o cliente do CM precisa existir antes do primeiro evento; e os nós E2 conectam por último, já com tudo pronto para atender uma subscrição.

#### <a id="CmfLenaSimulation::Setup"></a>CmfLenaSimulation::Setup()

Monta tudo antes de Simulator::Run(): rede, arquivos, traces, cliente do CM, nós E2 (que já conectam à RIC) e os laços periódicos.

```cpp
void
CmfLenaSimulation::Setup()
```

#### <a id="CmfLenaSimulation::BuildNetwork"></a>CmfLenaSimulation::BuildNetwork()

Gera a grade, os UEs com mobilidade, a pilha NR com os algoritmos de handover, o EPC, a rede IP e o tráfego de descida.

```cpp
void
CmfLenaSimulation::BuildNetwork()
```

#### <a id="CmfLenaSimulation::ConnectTraces"></a>CmfLenaSimulation::ConnectTraces()

Liga os traces de PHY e RRC aos métodos On*().

```cpp
void
CmfLenaSimulation::ConnectTraces()
```

#### <a id="CmfLenaSimulation::OpenFiles"></a>CmfLenaSimulation::OpenFiles()

Cria --outputDir e os CSVs com os cabeçalhos.

```cpp
void
CmfLenaSimulation::OpenFiles()
```

### <a id="Traces-da-pilha"></a>Traces da pilha

Os métodos abaixo são chamados pela própria pilha, no instante simulado do evento. Eles só acumulam: contam, anotam o CSV e enfileiram o evento para o CM. Toda conversão para KPI fica em CollectKpis().

#### <a id="CmfLenaSimulation::OnSlot"></a>CmfLenaSimulation::OnSlot()

Trace SlotDataStats da PHY do gNB, uma vez por slot: acumula os REs de dados usados e disponíveis da célula.

```cpp
void
CmfLenaSimulation::OnSlot(const SfnSf&,
                          uint32_t,
                          uint32_t usedReg,
                          uint32_t,
                          uint32_t availRb,
                          uint32_t availSym,
                          uint16_t,
                          uint16_t cellId)
```

#### <a id="CmfLenaSimulation::OnHandoverStart"></a>CmfLenaSimulation::OnHandoverStart()

Trace HandoverStart do RRC do UE: registra o handover (ho.csv, CM), detecta ping-pong e conta na célula de origem.

```cpp
void
CmfLenaSimulation::OnHandoverStart(uint64_t imsi, uint16_t cellId, uint16_t, uint16_t target)
```

#### <a id="CmfLenaSimulation::OnHandoverEndOk"></a>CmfLenaSimulation::OnHandoverEndOk()

Trace HandoverEndOk: o UE completou o acesso à célula de destino.

```cpp
void
CmfLenaSimulation::OnHandoverEndOk(uint64_t, uint16_t, uint16_t)
```

#### <a id="CmfLenaSimulation::OnHandoverEndError"></a>CmfLenaSimulation::OnHandoverEndError()

Trace HandoverEndError: o acesso à célula de destino falhou.

```cpp
void
CmfLenaSimulation::OnHandoverEndError(uint64_t, uint16_t, uint16_t)
```

#### <a id="CmfLenaSimulation::OnRlf"></a>CmfLenaSimulation::OnRlf()

Trace RadioLinkFailure: registra a falha de enlace (rlf.csv, CM).

```cpp
void
CmfLenaSimulation::OnRlf(uint64_t imsi, uint16_t cellId, uint16_t)
```

### <a id="KPIs"></a>KPIs

CollectKpis() fecha um período de --kpiPeriod: transforma os contadores acumulados pelos traces em KPIs, grava kpi.csv, atualiza as médias do resumo e dispara o reporte ao CM. As indicações KPM (SendKpmIndication) leem os KPIs do último período fechado; não recalculam nada.

#### <a id="CmfLenaSimulation::CollectKpis"></a>CmfLenaSimulation::CollectKpis()

Fecha o período de KPIs: satisfação por UE e por célula, ocupação de PRBs, kpi.csv, médias do resumo e reporte ao CM.

```cpp
void
CmfLenaSimulation::CollectKpis()
```

#### <a id="CmfLenaSimulation::Progress"></a>CmfLenaSimulation::Progress()

Imprime o progresso e a razão entre tempo simulado e real.

```cpp
void
CmfLenaSimulation::Progress()
```

### <a id="Relatorios-ao-Conflict-Manager"></a>Relatórios ao Conflict Manager

Mesmo formato do nori-cmf.cc. O CM recebe da RAN o que só ela sabe e o grava nos CSVs de resultado do experimento:

```text
  POST /ric/v1/cmf/results/events   lote de eventos de handover e RLF
  POST /ric/v1/cmf/results/samples  disponibilidade por célula e
                                    satisfação média, uma vez por período
  POST /ric/v1/cmf/pmdata           dados de PM por célula (ImCD1), que o
                                    CM usa para avaliar o efeito das
                                    decisões dos xApps
```

Os eventos são acumulados e enviados em lote a cada período (ou antes, se passarem de 1 MiB), para não gerar um POST por handover.

#### <a id="CmfLenaSimulation::AddCmEvent"></a>CmfLenaSimulation::AddCmEvent()

Acumula um evento (objeto JSON) para o próximo envio em lote.

```cpp
void
CmfLenaSimulation::AddCmEvent(const std::string& json)
```

#### <a id="CmfLenaSimulation::FlushCmEvents"></a>CmfLenaSimulation::FlushCmEvents()

Envia os eventos acumulados num único POST.

```cpp
void
CmfLenaSimulation::FlushCmEvents()
```

#### <a id="CmfLenaSimulation::ReportToCm"></a>CmfLenaSimulation::ReportToCm()

Envia ao CM os eventos acumulados, a amostra do período e os dados de PM por célula.

```cpp
void
CmfLenaSimulation::ReportToCm()
```

### <a id="Interface-E2"></a>Interface E2

Mesmos nós, funções e medidas do nori-cmf.cc. Cada célula é um nó E2 independente (ns3::E2Termination do módulo NORI, sobre o e2sim), com gNB-ID igual ao id da grade. O ciclo de vida é o da O-RAN WG3:

```text
  1. E2 Setup: o nó conecta ao e2term por SCTP e anuncia as funções RAN
     KPM (200) e RIC Control (300);
  2. RIC Subscription: um xApp subscreve a função KPM; a partir daí a
     célula manda uma RIC Indication por período a cada subscrição;
  3. RIC Control: um xApp, via Conflict Manager, pede a mudança de um
     parâmetro RAN; o nó aplica e o e2sim responde com o ACK (o CM espera
     por ele no modo awaitAck).
```

Os callbacks do e2sim rodam nas threads dele. O padrão usado em todos é: decodificar o PDU na própria thread do e2sim e agendar o efeito com Simulator::ScheduleWithContext(…, Seconds(0), …), que o RealtimeSimulatorImpl executa na thread do simulador no instante atual.

#### <a id="CmfLenaSimulation::SetupE2Terminations"></a>CmfLenaSimulation::SetupE2Terminations()

Cria um nó E2 por célula e o conecta ao e2term.

```cpp
void
CmfLenaSimulation::SetupE2Terminations()
```

#### <a id="CmfLenaSimulation::KpmSubscriptionCallback"></a>CmfLenaSimulation::KpmSubscriptionCallback()

Callback de subscrição KPM do e2sim (thread do e2sim).

```cpp
void
CmfLenaSimulation::KpmSubscriptionCallback(uint32_t idx, E2AP_PDU_t* pdu)
```

#### <a id="CmfLenaSimulation::AddKpmSubscription"></a>CmfLenaSimulation::AddKpmSubscription()

Registra a subscrição e inicia as indicações (thread do simulador).

```cpp
void
CmfLenaSimulation::AddKpmSubscription(uint32_t idx,
                                      E2Termination::RicSubscriptionRequest_rval_s params)
```

#### <a id="CmfLenaSimulation::SendKpmIndication"></a>CmfLenaSimulation::SendKpmIndication()

Monta e envia uma indicação KPM a cada subscrição da célula.

```cpp
void
CmfLenaSimulation::SendKpmIndication(uint32_t idx)
```

#### <a id="CmfLenaSimulation::RicControlCallback"></a>CmfLenaSimulation::RicControlCallback()

Callback de RIC Control do e2sim (thread do e2sim): decodifica os parâmetros RAN e agenda a aplicação.

```cpp
void
CmfLenaSimulation::RicControlCallback(uint32_t idx, E2AP_PDU_t* pdu)
```

#### <a id="CmfLenaSimulation::ApplyDecision"></a>CmfLenaSimulation::ApplyDecision()

Aplica um parâmetro RAN à célula (thread do simulador).

```cpp
void
CmfLenaSimulation::ApplyDecision(ControlDecision d)
```

### <a id="Execucao-e-resumo"></a>Execução e resumo

#### <a id="CmfLenaSimulation::WriteSummary"></a>CmfLenaSimulation::WriteSummary()

Escreve summary.txt e o repete no terminal.

```cpp
void
CmfLenaSimulation::WriteSummary()
```

#### <a id="CmfLenaSimulation::Run"></a>CmfLenaSimulation::Run()

Roda a simulação, esvazia o reporte ao CM e escreve o resumo.

```cpp
void
CmfLenaSimulation::Run()
```

### <a id="Programa-principal"></a>Programa principal

#### <a id="main"></a>main()

Lê as opções, ajusta os padrões globais da pilha, escolhe o simulador (tempo real com E2, de eventos discretos sem) e roda o cenário.

Dois padrões do 5G-LENA são alterados para todo o programa: o buffer de transmissão do RLC UM sobe para 10 MiB, para que os perfis de 24 Mb/s não percam pacotes no RLC antes de a rádio ter chance de escoá-los; e a detecção de RLF na PHY do UE, sem a qual o trace RadioLinkFailure nunca dispara, é ligada explicitamente (já é o padrão no 5G-LENA 3.3, mas o cenário não deve depender disso).

```cpp
int
main(int argc, char* argv[])
```
