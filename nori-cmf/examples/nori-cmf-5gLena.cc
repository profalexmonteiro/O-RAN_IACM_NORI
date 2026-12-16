/* -*-  Mode: C++; c-file-style: "gnu"; indent-tabs-mode:nil; -*- */

// SPDX-License-Identifier: GPL-2.0-only

/**
 * @ingroup examples
 * @file nori-cmf-5gLena.cc
 * @brief Cenário do nori-cmf (19 células, MRO e MLB disputando a fronteira de handover) sobre a pilha completa do 5G-LENA.
 *
 * O nori-cmf.cc reproduz o experimento do artigo do CMF (Adamczyk & Kliks,
 * IEEE ComMag 2023) com um modelo analítico de RAN, calibrado contra os CSVs
 * publicados e capaz de rodar 380 UEs em tempo real. Este arquivo roda o
 * mesmo experimento sobre a pilha 5G NR completa do 5G-LENA (CTTC): PHY com
 * canal 3GPP, MAC com escalonador proporcional justo, RLC, PDCP, RRC com
 * relatórios de medida, handover pela interface X2 e núcleo EPC. Ocupação de
 * PRBs, SINR, vazão, handovers e falhas de enlace deixam de ser fórmulas e
 * passam a ser medidos na própria pilha.
 *
 * O que é igual ao nori-cmf.cc, de propósito, para que xApps, Conflict
 * Manager e scripts funcionem sem nenhuma mudança:
 *  - a geometria: fileiras de 3-4-5-4-3 estações base, ISD de 1200 m,
 *    células numeradas de 1 a 19 na mesma ordem;
 *  - os nós E2: um por célula, com as funções RAN KPM (200) e RIC Control
 *    (300), os mesmos nomes de medida KPM e os mesmos IDs de parâmetro RAN
 *    (1 CIO, 2 histerese, 3 TTT, em mili-unidades);
 *  - o reporte ao Conflict Manager (--cmUrl): eventos de handover e RLF,
 *    amostras por célula e dados de PM, em http ou em https com mTLS.
 *
 * Arquitetura de uma rodada com a RIC:
 *
 *    ns-3 (este programa)                 Near-RT RIC (Kubernetes)
 *    +-----------------------------+      +-----------------------------+
 *    | 19 gNBs 5G-LENA + 1 EPC     |      |                             |
 *    | NoriA3CioHandoverAlgorithm  |  E2  | e2term <-> rtmgr <-> xApps  |
 *    | 19 E2Termination (e2sim) ---+------+--> MRO, MLB, ML             |
 *    |                             |      |        |  RIC Control       |
 *    | CmReporter (thread) --------+ REST |        v                    |
 *    +-----------------------------+------+--> Conflict Manager         |
 *                                         +-----------------------------+
 *
 * Os xApps recebem indicações KPM, decidem e mandam RIC Control Requests ao
 * Conflict Manager, que detecta e resolve conflitos e repassa as decisões
 * aceitas ao nó E2. Este programa aplica toda RIC Control que chega, sem
 * noção de conflito; a mitigação é papel exclusivo do CM.
 *
 * Os resultados não são comparáveis valor a valor com os CSVs do artigo de
 * referência: este cenário valida o comportamento do laço RIC/CM num modelo
 * de RAN mais realista, em escala reduzida.
 *
 * DESEMPENHO. A pilha completa não acompanha o tempo real nesta escala.
 * Medido com 2 s simulados, sem tráfego e canal TwoRay: 1 UE roda a 0,52x
 * do tempo real, 19 UEs a 0,19x e 60 UEs a 0,04x; o canal ThreeGpp é cerca
 * de 4x mais lento. Com tráfego: 38 UEs a cerca de 0,04x, 19 UEs a cerca de
 * 0,08x. O custo cresce com o número de gNBs (todo gNB processa todo slot,
 * mesmo vazio) e com o produto UEs x gNBs (cada UE recebe sinal e
 * interferência de todas as células). Com E2, o simulador de tempo real roda
 * atrasado (modo BestEffort): a RIC recebe as indicações KPM mais espaçadas
 * em tempo de relógio, e as RIC Control são aplicadas no instante simulado em
 * que chegam; nenhum evento se perde. Use poucos UEs (padrão 38, 2 por
 * célula) e tempos curtos. Com 380 UEs, a conexão simultânea de todos falha
 * no RRC do 5G-LENA (RNTI 0 em nr-rrc-protocol-ideal.cc).
 *
 * HANDOVER. O NrHelper do 5G-LENA 3.3 guarda o tipo do algoritmo de handover
 * mas nunca o instancia, e o A3 nativo do LTE fixa histerese e TTT nos UEs,
 * o que impediria mudá-los por RIC Control. Aqui cada gNB recebe um
 * NoriA3CioHandoverAlgorithm, ligado à mão ao RRC. Os UEs reportam o RSRP da
 * servidora e das vizinhas a cada 120 ms (evento A3 com offset de -15 dB,
 * repetido), e o gNB avalia o A3 com os valores atuais da célula:
 * Mn + CIOn > Ms + CIOs + Hys durante o TTT, a mesma regra do nori-cmf.cc.
 * O TTT tem resolução de 120 ms, o intervalo dos relatórios.
 *
 * DUPLEXAÇÃO. TDD com o padrão DL|DL|DL|UL|UL|... (--tddPattern). Com o
 * padrão do 5G-LENA (F|F|..., slots flexíveis), o UE half-duplex recebe,
 * durante um handover, ordem de transmitir controle de subida enquanto
 * recebe dados, e a simulação aborta ("Cannot TX while RX"). FDD com duas
 * partes de banda também falha, no RRC (reconfiguração fora de ordem com 19
 * células).
 *
 * KPIs, por período de --kpiPeriod:
 *  - ocupação de PRBs: elementos de recurso de dados usados sobre os
 *    disponíveis (trace SlotDataStats da PHY), em porcentagem
 *    (RRU.PrbUsedDl de 0 a 100, com RRU.PrbAvailDl = 100, a escala do
 *    nori-cmf). O denominador inclui os slots de subida; com tráfego só de
 *    descida e o padrão TDD padrão (6 slots DL em 10), a ocupação satura
 *    perto de 60 %;
 *  - satisfação do UE: bytes recebidos sobre bytes oferecidos pela aplicação
 *    no período, para os UEs conectados com sessão ativa;
 *  - handovers (HandoverStart), ping-pongs (volta à célula anterior em até
 *    --pingPongPeriod) e RLFs (RadioLinkFailure), atribuídos à célula de
 *    origem.
 * Não há controle de admissão, e por isso não há bloqueio de chamada (cb).
 *
 * Saídas em --outputDir: ho.csv, pp.csv, rlf.csv, kpi.csv (uma linha por
 * célula e período, com os parâmetros de handover em vigor) e summary.txt.
 *
 * Uso:
 *   ./ns3 run "nori-cmf-5gLena --useE2=0 --simTime=60"
 *   ./ns3 run "nori-cmf-5gLena --ipE2TermRic=10.244.0.7 --cmUrl=http://10.96.0.10:8080"
 *   mTLS: --cmUrl=https://<ip>:8445 --cmTlsCert=... --cmTlsKey=... --cmTlsCa=...
 *         --cmTlsServerName=service-ricplt-conflictmgr-http.ricplt
 */

#include "ns3/antenna-module.h"
#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/mobility-module.h"
#include "ns3/network-module.h"
#include "ns3/nori-module.h"
#include "ns3/nr-module.h"
#include "ns3/point-to-point-module.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// HTTPS com mTLS até o Conflict Manager (--cmUrl=https://...): compilado só
// quando há OpenSSL (libssl-dev); o CMakeLists liga a biblioteca nesse caso.
#if __has_include(<openssl/ssl.h>)
#define NORI_CM_TLS 1
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#else
#define NORI_CM_TLS 0
#endif

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("NoriCmf5gLena");

namespace
{

// ---------------------------------------------------------------------------
// Constantes do cenário
// ---------------------------------------------------------------------------
//
// Valores que precisam coincidir com o nori-cmf.cc e com os xApps: mudá-los
// aqui quebra a compatibilidade com o MRO, o MLB e o Conflict Manager.

/// Número de estações base (fileiras de 3-4-5-4-3), como no nori-cmf.cc. O
/// Conflict Manager espera as 19 células na configuração de resultados.
constexpr uint32_t N_BS = 19;
/// Escala da ocupação reportada (porcentagem), a mesma do nori-cmf.cc: os
/// limiares do MLB foram calibrados para RRU.PrbUsedDl de 0 a 100, com
/// RRU.PrbAvailDl fixo em 100, qualquer que seja a grade real de PRBs da
/// PHY.
constexpr uint32_t PRB_SCALE = 100;
/// PLMN anunciada pelos nós E2 (cabeçalho KPM e relatório de recursos).
const std::string PLMN_ID = "111";
/// ID da função RAN do service model KPM, o mesmo que os xApps subscrevem.
constexpr long RAN_FUNCTION_KPM = 200;
/// ID da função RAN do service model RIC Control (E2SM-RC).
constexpr long RAN_FUNCTION_RC = 300;

// ---------------------------------------------------------------------------
// Estado de handover compartilhado
// ---------------------------------------------------------------------------
//
// Os parâmetros de handover de cada célula ficam numa tabela global porque
// dois lados precisam deles: a simulação os escreve quando chega uma RIC
// Control, e os algoritmos de handover dos 19 gNBs os leem a cada relatório
// de medida. O A3 da célula servidora usa também o CIO das vizinhas, então
// um algoritmo lê parâmetros de outras células. Todo acesso acontece na
// thread do simulador (as RIC Control chegam por ScheduleWithContext), por
// isso a tabela dispensa trava.

/// Parâmetros de handover de uma célula, alteráveis em tempo de execução
/// por RIC Control. Os valores iniciais vêm de --defaultCio,
/// --defaultHysteresis e --defaultTtt.
struct CellHoParams
{
    double cioDb{0.0};        //!< Cell Individual Offset [dB], escrito pelo MLB
    double hysteresisDb{1.0}; //!< histerese do A3 [dB], escrita pelo MRO
    double tttS{0.08};        //!< Time-To-Trigger [s], escrito pelo MRO
};

/// Parâmetros por cellId do 5G-LENA (não pelo id 1..19 da grade), a chave
/// que o RRC usa nos relatórios de medida.
std::map<uint16_t, CellHoParams> g_cellParams;

/// Handovers disparados pelos algoritmos (TriggerHandover). Comparado com
/// os HandoverStart vistos nos UEs, mostra se algum pedido se perdeu no
/// caminho X2 (preparação recusada, por exemplo).
uint64_t g_hoTriggered = 0;

// ---------------------------------------------------------------------------
// Cliente REST do Conflict Manager
// ---------------------------------------------------------------------------
//
// Copiado do nori-cmf.cc (CmTlsConfig, CmReporter, JsonNum,
// WallClockRfc3339); mudanças devem ser feitas nos dois arquivos. O cliente
// é deliberadamente mínimo, com sockets POSIX e OpenSSL, para não acrescentar
// dependências ao ns-3: uma conexão por requisição (Connection: close), sem
// keep-alive nem chunked encoding, o que basta para algumas dezenas de POSTs
// por segundo.

/// Credenciais do cliente para --cmUrl=https://... (mTLS com o CM do IACM:
/// a identidade do cliente é o SAN URI urn:uuid do certificado).
struct CmTlsConfig
{
    std::string cert;       //!< certificado do cliente (PEM)
    std::string key;        //!< chave do cliente (PEM)
    std::string ca;         //!< CA que assinou o certificado do CM (PEM)
    std::string serverName; //!< nome no certificado do CM; vazio: o host da URL
};

/// Envia documentos JSON (POST) à interface REST do Conflict Manager
/// (ric-plt-conflictmgr). As requisições são enfileiradas e enviadas em ordem
/// por uma thread de trabalho, para que a rede nunca bloqueie o simulador de
/// tempo real.
///
/// http://host:port envia em claro, como antes. https://host:port exige TLS
/// 1.3 com certificado de cliente (CmTlsConfig) e verifica o certificado do
/// CM contra a CA e o nome do servidor.
///
/// Modelo de threads: Post() é chamado pela thread do simulador e só
/// enfileira (custo de uma cópia de string sob trava); Worker() consome a
/// fila numa thread própria. A fila é limitada a MAX_QUEUE requisições: se o
/// CM ficar inacessível, o excedente é descartado e contado em Failed(), em
/// vez de a memória crescer sem limite.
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

/// Número JSON com precisão de ida e volta (o CM o reescreve com a
/// representação mais curta, como o repr() do Python).
std::string
JsonNum(double v)
{
    std::ostringstream os;
    os << std::setprecision(17) << v;
    return os.str();
}

/// Hora de relógio UTC, RFC 3339 com milissegundos (timestamp dos dados de PM).
/// É o relógio de parede, não o simulado: o CM correlaciona os dados de PM
/// com as decisões dos xApps, que têm carimbo de tempo real.
std::string
WallClockRfc3339()
{
    const auto now = std::chrono::system_clock::now();
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    const std::time_t secs = static_cast<std::time_t>(ms / 1000);
    std::tm tm{};
    gmtime_r(&secs, &tm);
    char buf[80];
    std::snprintf(buf,
                  sizeof(buf),
                  "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                  tm.tm_year + 1900,
                  tm.tm_mon + 1,
                  tm.tm_mday,
                  tm.tm_hour,
                  tm.tm_min,
                  tm.tm_sec,
                  static_cast<int>(ms % 1000));
    return buf;
}

} // namespace

namespace ns3
{

// ---------------------------------------------------------------------------
// Algoritmo de handover A3 com CIO
// ---------------------------------------------------------------------------
//
// No 5G-LENA, como no módulo LTE do qual herda o RRC, o algoritmo de handover
// é um objeto do gNB que conversa com o RRC por um par de SAPs (Service
// Access Points): o RRC oferece NrHandoverManagementSapUser (configurar
// medidas nos UEs, disparar um handover) e consome
// NrHandoverManagementSapProvider (receber os relatórios de medida). O
// algoritmo fica entre os dois: o RRC entrega cada relatório, e o algoritmo
// decide se e para onde o UE deve ir.
//
// A divisão de trabalho escolhida é a de um gNB "inteligente": o UE só mede
// e reporta, e toda a regra do evento A3 (TS 38.331, 5.5.4.4) é avaliada no
// gNB com os parâmetros atuais da célula. Isso permite que uma RIC Control
// mude CIO, histerese e TTT a qualquer momento, sem reconfigurar o RRC dos
// UEs.

/**
 * A3 avaliado no gNB com CIO, histerese e TTT da célula, lidos a cada
 * relatório de medida (podem mudar durante a simulação).
 *
 * Condição de entrada, com M em dBm e os demais termos em dB:
 *
 *     Mn + CIOn > Ms + CIOs + Hys
 *
 * onde Ms é o RSRP da servidora, Mn o da melhor vizinha, CIOs e CIOn os
 * offsets individuais das duas células e Hys a histerese da servidora. Os
 * termos Ofn, Ofs (offsets de frequência) e Off (offset do A3) da norma são
 * zero: todas as células estão na mesma portadora. Se a condição vale para a
 * mesma vizinha durante o TTT da servidora, o algoritmo pede o handover ao
 * RRC, que segue o procedimento X2 normal (Handover Request, Ack,
 * RRCReconfiguration, Path Switch).
 *
 * O TTT é avaliado na chegada dos relatórios (a cada 120 ms), então um TTT
 * configurado de 80 ms equivale, na prática, a dois relatórios seguidos.
 */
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

NS_OBJECT_ENSURE_REGISTERED(NoriA3CioHandoverAlgorithm);

NoriA3CioHandoverAlgorithm::NoriA3CioHandoverAlgorithm()
{
    m_sapProvider = new MemberNrHandoverManagementSapProvider<NoriA3CioHandoverAlgorithm>(this);
}

NoriA3CioHandoverAlgorithm::~NoriA3CioHandoverAlgorithm() = default;

TypeId
NoriA3CioHandoverAlgorithm::GetTypeId()
{
    static TypeId tid = TypeId("ns3::NoriA3CioHandoverAlgorithm")
                            .SetParent<NrHandoverAlgorithm>()
                            .SetGroupName("Nori")
                            .AddConstructor<NoriA3CioHandoverAlgorithm>();
    return tid;
}

void
NoriA3CioHandoverAlgorithm::SetNrHandoverManagementSapUser(NrHandoverManagementSapUser* s)
{
    m_sapUser = s;
}

NrHandoverManagementSapProvider*
NoriA3CioHandoverAlgorithm::GetNrHandoverManagementSapProvider()
{
    return m_sapProvider;
}

void
NoriA3CioHandoverAlgorithm::DoInitialize()
{
    // Evento A3 com offset -15 dB, sem histerese nem TTT no UE: toda vizinha
    // a menos de 15 dB da servidora entra no relatório, repetido a cada
    // 120 ms enquanto a condição vale. A decisão fica no gNB.
    //
    // Por que um A3 e não um relatório periódico: o RRC do 5G-LENA não
    // aceita o critério PERIODICAL (NS_ASSERT). Um A3 com offset bem
    // negativo tem o mesmo efeito, porque a condição vale para qualquer
    // vizinha audível, e o 5G-LENA repete o relatório a cada reportInterval
    // (reportAmount infinito) enquanto ela valer.
    NrRrcSap::ReportConfigEutra rc;
    rc.eventId = NrRrcSap::ReportConfigEutra::EVENT_A3;
    rc.a3Offset = -30; // IE em passos de 0,5 dB
    rc.hysteresis = 0;
    rc.timeToTrigger = 0;
    rc.reportOnLeave = false;
    rc.triggerQuantity = NrRrcSap::ReportConfigEutra::RSRP;
    rc.reportInterval = NrRrcSap::ReportConfigEutra::MS120;
    m_measIds = m_sapUser->AddUeMeasReportConfigForHandover(rc);
    NrHandoverAlgorithm::DoInitialize();
}

void
NoriA3CioHandoverAlgorithm::DoDispose()
{
    delete m_sapProvider;
    m_sapProvider = nullptr;
    NrHandoverAlgorithm::DoDispose();
}

void
NoriA3CioHandoverAlgorithm::DoReportUeMeas(uint16_t rnti, NrRrcSap::MeasResults mr)
{
    // O RRC entrega aqui todos os relatórios do UE, inclusive os de medidas
    // configuradas por outros componentes: só interessam os nossos measIds.
    if (std::find(m_measIds.begin(), m_measIds.end(), mr.measId) == m_measIds.end())
    {
        return;
    }
    // Lado direito do A3: RSRP da servidora mais o seu CIO. O relatório traz
    // o RSRP quantizado (TS 36.133, 9.1.4: faixa 0..97, passos de 1 dB);
    // RsrpRange2Dbm converte de volta para dBm.
    const CellHoParams& serving = g_cellParams[m_cellId];
    const double servingQ =
        nr::EutranMeasurementMapping::RsrpRange2Dbm(mr.measResultPCell.rsrpResult) +
        serving.cioDb;
    // Lado esquerdo: a melhor vizinha já com o seu CIO. No 5G-LENA o
    // physCellId reportado é o próprio cellId, a chave de g_cellParams.
    uint16_t best = 0;
    double bestQ = -1e9;
    if (mr.haveMeasResultNeighCells)
    {
        for (const auto& n : mr.measResultListEutra)
        {
            if (!n.haveRsrpResult || n.physCellId == m_cellId)
            {
                continue;
            }
            const double q = nr::EutranMeasurementMapping::RsrpRange2Dbm(n.rsrpResult) +
                             g_cellParams[n.physCellId].cioDb;
            if (q > bestQ)
            {
                bestQ = q;
                best = n.physCellId;
            }
        }
    }
    // Condição de entrada falsa: cancela qualquer TTT em curso deste UE.
    if (best == 0 || bestQ <= servingQ + serving.hysteresisDb)
    {
        m_pending.erase(rnti);
        return;
    }
    // Condição verdadeira: conta o TTT a partir da primeira vez em que esta
    // vizinha venceu. Trocar de candidata reinicia a contagem, como na
    // norma, em que o TTT é por célula.
    Pending& p = m_pending[rnti];
    if (p.target != best)
    {
        p.target = best; // reinicia o TTT para a nova candidata
        p.since = Simulator::Now();
    }
    if (Simulator::Now() - p.since >= Seconds(serving.tttS))
    {
        m_pending.erase(rnti);
        ++g_hoTriggered;
        m_sapUser->TriggerHandover(rnti, best);
    }
}

} // namespace ns3

namespace
{

// ---------------------------------------------------------------------------
// Configuração e modelo de dados
// ---------------------------------------------------------------------------
//
// LenaConfig reúne as opções de linha de comando. Cell e Ue guardam o estado
// que a simulação acumula entre dois períodos de KPI: contadores que os
// traces da pilha incrementam e CollectKpis() zera.

/// Configuração do cenário (linha de comando). Os nomes das opções estão em
/// main(); os padrões abaixo reproduzem o nori-cmf.cc onde faz sentido.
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

/// Parâmetro RAN de uma RIC Control (IDs do nori-cmf.cc).
struct ControlDecision
{
    uint16_t cellId{0}; //!< id da célula na grade (1..19)
    int parameter{0}; //!< 1 CIO, 2 histerese, 3 TTT
    double value{0.0}; //!< em dB ou em s (já convertido das mili-unidades)
};

/// Uma célula: dispositivo, contadores do período, janelas do MRO e estado E2.
///
/// Cada célula tem dois identificadores. O id (1..19) é a posição na grade:
/// é o que os xApps, o CM e os CSVs conhecem. O nrCellId é o atribuído pelo
/// 5G-LENA, usado pelo RRC, pelos relatórios de medida e pelos traces; não é
/// consecutivo (o gNB 1 recebe o cellId 3, por exemplo). A conversão é feita
/// por CmfLenaSimulation::CellById() e por m_cells[id - 1].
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

/// Um UE: dispositivo, tráfego do período e histórico de handover.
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

// ---------------------------------------------------------------------------
// Simulação
// ---------------------------------------------------------------------------
//
// CmfLenaSimulation monta a rede, liga os traces da pilha e conduz três
// laços periódicos, todos na thread do simulador:
//
//   CollectKpis       a cada --kpiPeriod: fecha o período, escreve kpi.csv e
//                     reporta ao CM;
//   SendKpmIndication a cada --e2Periodicity, por célula subscrita;
//   Progress          a cada --progressEvery: uma linha no terminal.
//
// Há outras duas fontes de eventos, fora da thread do simulador: as threads
// do e2sim, que entregam subscrições e RIC Control, e a thread do
// CmReporter. As do e2sim nunca tocam o estado diretamente: agendam o
// trabalho com Simulator::ScheduleWithContext, que o RealtimeSimulatorImpl
// aceita de outras threads.

/// O cenário completo: rede, traces, KPIs, E2 e reporte ao CM.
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

// ---------------------------------------------------------------------------
// Construção da rede
// ---------------------------------------------------------------------------
//
// A ordem em Setup() importa: os algoritmos de handover são inicializados
// dentro de BuildNetwork(), antes de os UEs conectarem; o cliente do CM
// precisa existir antes do primeiro evento; e os nós E2 conectam por último,
// já com tudo pronto para atender uma subscrição.

void
CmfLenaSimulation::Setup()
{
    BuildNetwork();
    OpenFiles();
    ConnectTraces();
    if (!m_cfg.cmUrl.empty())
    {
        CmTlsConfig tls{m_cfg.cmTlsCert, m_cfg.cmTlsKey, m_cfg.cmTlsCa, m_cfg.cmTlsServerName};
        std::string error;
        NS_ABORT_MSG_IF(!m_cm.Start(m_cfg.cmUrl, tls, error),
                        "Invalid --cmUrl " << m_cfg.cmUrl << ": " << error);
        std::cout << "Reporting events, KPI samples and PM data to the Conflict Manager at "
                  << m_cfg.cmUrl << std::endl;
    }
    SetupE2Terminations();
    Simulator::Schedule(Seconds(m_cfg.kpiPeriod), &CmfLenaSimulation::CollectKpis, this);
    Simulator::Schedule(Seconds(m_cfg.progressEvery), &CmfLenaSimulation::Progress, this);
}

void
CmfLenaSimulation::BuildNetwork()
{
    m_gnbNodes.Create(N_BS);
    m_ueNodes.Create(m_cfg.nUe);

    // Fileiras de 3-4-5-4-3 a uma ISD umas das outras, centradas em (1000,
    // 1000): a mesma grade e a mesma numeração de BuildBaseStations() do
    // nori-cmf.cc. A fileira r tem rows[r] sítios, centrados em x; as
    // fileiras distam uma ISD em y. A célula 1 fica no canto inferior
    // esquerdo e a 19 no superior direito.
    const Vector centre(1000.0, 1000.0, 0.0);
    const std::array<int, 5> rows{3, 4, 5, 4, 3};
    Ptr<ListPositionAllocator> bsAlloc = CreateObject<ListPositionAllocator>();
    std::vector<Vector> bsPos;
    for (int r = 0; r < 5; ++r)
    {
        const double y = centre.y + (r - 2) * m_cfg.isd;
        const double x0 = centre.x - (rows[r] - 1) * 0.5 * m_cfg.isd;
        for (int c = 0; c < rows[r]; ++c)
        {
            bsPos.emplace_back(x0 + c * m_cfg.isd, y, m_cfg.bsHeight);
            bsAlloc->Add(bsPos.back());
        }
    }
    MobilityHelper bsMob;
    bsMob.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    bsMob.SetPositionAllocator(bsAlloc);
    bsMob.Install(m_gnbNodes);

    // UEs uniformes no retângulo que cobre a grade, em passeio aleatório.
    // Cada UE anda em linha reta por 30 s com velocidade constante, depois
    // sorteia nova direção; nas bordas, reflete. A mistura de 80 % de
    // pedestres (5 m/s) e 20 % de veículos (25 m/s) é a do nori-cmf.cc. O
    // stream 1 fixo torna posições, velocidades e perfis de tráfego
    // reprodutíveis para um mesmo --rngRun.
    Rectangle bounds(centre.x - 2.5 * m_cfg.isd,
                     centre.x + 2.5 * m_cfg.isd,
                     centre.y - 2.5 * m_cfg.isd,
                     centre.y + 2.5 * m_cfg.isd);
    Ptr<UniformRandomVariable> u = CreateObject<UniformRandomVariable>();
    u->SetStream(1);
    for (uint32_t i = 0; i < m_cfg.nUe; ++i)
    {
        const double speed =
            u->GetValue() < m_cfg.pedestrianShare ? m_cfg.pedestrianSpeed : m_cfg.vehicleSpeed;
        MobilityHelper m;
        m.SetMobilityModel("ns3::RandomWalk2dMobilityModel",
                           "Bounds",
                           RectangleValue(bounds),
                           "Mode",
                           StringValue("Time"),
                           "Time",
                           TimeValue(Seconds(30)),
                           "Speed",
                           StringValue("ns3::ConstantRandomVariable[Constant=" +
                                       std::to_string(speed) + "]"));
        Ptr<ListPositionAllocator> a = CreateObject<ListPositionAllocator>();
        a->Add(Vector(u->GetValue(bounds.xMin, bounds.xMax),
                      u->GetValue(bounds.yMin, bounds.yMax),
                      m_cfg.ueHeight));
        m.SetPositionAllocator(a);
        m.Install(m_ueNodes.Get(i));
    }

    // --- pilha NR ---
    //
    // Antenas de um elemento isotrópico, nos gNBs e nos UEs: células
    // omnidirecionais, como as do nori-cmf.cc (sem setorização). Com um
    // único elemento não há ganho de arranjo, e o beamforming ideal por
    // caminho direto é apenas o que o helper exige para montar a PHY. O
    // escalonador é o proporcional justo em OFDMA, que divide os PRBs entre
    // os UEs em cada slot.
    m_epc = CreateObject<NrPointToPointEpcHelper>();
    Ptr<IdealBeamformingHelper> bf = CreateObject<IdealBeamformingHelper>();
    m_nr = CreateObject<NrHelper>();
    m_nr->SetBeamformingHelper(bf);
    m_nr->SetEpcHelper(m_epc);
    bf->SetAttribute("BeamformingMethod", TypeIdValue(DirectPathBeamforming::GetTypeId()));
    m_nr->SetSchedulerTypeId(TypeId::LookupByName("ns3::NrMacSchedulerOfdmaPF"));
    for (bool gnb : {true, false})
    {
        auto set = [&](const std::string& n, const AttributeValue& v) {
            gnb ? m_nr->SetGnbAntennaAttribute(n, v) : m_nr->SetUeAntennaAttribute(n, v);
        };
        set("NumRows", UintegerValue(1));
        set("NumColumns", UintegerValue(1));
        set("AntennaElement", PointerValue(CreateObject<IsotropicAntennaModel>()));
    }
    m_nr->SetGnbPhyAttribute("Numerology", UintegerValue(m_cfg.numerology));
    m_nr->SetGnbPhyAttribute("TxPower", DoubleValue(m_cfg.txPowerDbm));
    m_nr->SetGnbPhyAttribute("Pattern", StringValue(m_cfg.tddPattern));

    // Espectro: uma banda de operação com uma portadora e uma parte de banda
    // (BWP), compartilhada por todas as células (reuso 1, como numa rede
    // macro real: a interferência entre células vem daí). A grade de PRBs é
    // derivada pela PHY a partir da banda e da numerologia. O canal combina
    // o cenário de pathloss 3GPP (UMa), a condição de visada padrão do
    // cenário e o modelo de canal escolhido: TwoRay é um modelo estatístico
    // rápido; ThreeGpp é o modelo de canal estocástico do TR 38.901,
    // completo e cerca de 4x mais caro.
    CcBwpCreator ccBwpCreator;
    CcBwpCreator::SimpleOperationBandConf bandConf(m_cfg.frequency, m_cfg.bandwidth, 1);
    bandConf.m_numBwp = 1;
    OperationBandInfo band = ccBwpCreator.CreateOperationBandContiguousCc(bandConf);
    Ptr<NrChannelHelper> channel = CreateObject<NrChannelHelper>();
    channel->ConfigureFactories(m_cfg.scenario, "Default", m_cfg.channelModel);
    channel->SetPathlossAttribute("ShadowingEnabled", BooleanValue(m_cfg.shadowing));
    channel->AssignChannelsToBands({band});
    BandwidthPartInfoPtrVector bwps = CcBwpCreator::GetAllBwps({band});

    // Streams fixos para as variáveis aleatórias da pilha (canal,
    // escalonador, acesso aleatório): a rodada só depende de --rngRun.
    NetDeviceContainer gnbDevs = m_nr->InstallGnbDevice(m_gnbNodes, bwps);
    NetDeviceContainer ueDevs = m_nr->InstallUeDevice(m_ueNodes, bwps);
    int64_t stream = 100;
    stream += m_nr->AssignStreams(gnbDevs, stream);
    stream += m_nr->AssignStreams(ueDevs, stream);

    // Células na ordem da grade: o id (1..19) é o do nó E2 e o do CM, como no
    // nori-cmf.cc; o cellId do 5G-LENA é outro (não consecutivo).
    m_cells.resize(N_BS);
    for (uint32_t i = 0; i < N_BS; ++i)
    {
        Cell& c = m_cells[i];
        c.dev = DynamicCast<NrGnbNetDevice>(gnbDevs.Get(i));
        c.id = i + 1;
        c.nrCellId = c.dev->GetCellId();
        c.pos = bsPos[i];
        m_cellByNr[c.nrCellId] = i;
        // Handover: um algoritmo por gNB, ligado ao RRC (o helper não o faz).
        // Os dois SAPs são trocados nos dois sentidos, e Initialize() roda
        // agora, em t = 0, para que a configuração de medidas já esteja no
        // RRC quando os UEs conectarem.
        Ptr<NrGnbRrc> rrc = c.dev->GetRrc();
        Ptr<NoriA3CioHandoverAlgorithm> algo = CreateObject<NoriA3CioHandoverAlgorithm>();
        algo->SetCellId(c.nrCellId);
        algo->SetNrHandoverManagementSapUser(rrc->GetNrHandoverManagementSapUser());
        rrc->SetNrHandoverManagementSapProvider(algo->GetNrHandoverManagementSapProvider());
        algo->Initialize();
        m_hoAlgos.push_back(algo);
        g_cellParams[c.nrCellId] =
            CellHoParams{m_cfg.defaultCio, m_cfg.defaultHysteresis, m_cfg.defaultTtt};
    }

    m_ues.resize(m_cfg.nUe);
    for (uint32_t i = 0; i < m_cfg.nUe; ++i)
    {
        Ue& ue = m_ues[i];
        ue.id = i + 1;
        ue.node = m_ueNodes.Get(i);
        ue.dev = DynamicCast<NrUeNetDevice>(ueDevs.Get(i));
        m_ueByImsi[ue.dev->GetImsi()] = i;
    }

    // --- EPC, internet e tráfego ---
    //
    // Topologia IP clássica dos exemplos do 5G-LENA: um host remoto ligado
    // ao PGW por um enlace ponto a ponto ideal (100 Gb/s, atraso zero), para
    // que o gargalo seja sempre a rádio. Os UEs recebem endereços do pool
    // 7.0.0.0/8 do EPC; o host remoto alcança esse pool pela interface 1, a
    // do enlace com o PGW.
    Ptr<Node> pgw = m_epc->GetPgwNode();
    NodeContainer remoteHostContainer;
    remoteHostContainer.Create(1);
    Ptr<Node> remoteHost = remoteHostContainer.Get(0);
    InternetStackHelper internet;
    internet.Install(remoteHostContainer);
    PointToPointHelper p2ph;
    p2ph.SetDeviceAttribute("DataRate", DataRateValue(DataRate("100Gb/s")));
    p2ph.SetDeviceAttribute("Mtu", UintegerValue(2500));
    p2ph.SetChannelAttribute("Delay", TimeValue(Seconds(0.0)));
    NetDeviceContainer internetDevices = p2ph.Install(pgw, remoteHost);
    Ipv4AddressHelper ipv4h;
    ipv4h.SetBase("1.0.0.0", "255.0.0.0");
    ipv4h.Assign(internetDevices);
    Ipv4StaticRoutingHelper routing;
    routing.GetStaticRouting(remoteHost->GetObject<Ipv4>())
        ->AddNetworkRouteTo(Ipv4Address("7.0.0.0"), Ipv4Mask("255.0.0.0"), 1);
    internet.Install(m_ueNodes);
    Ipv4InterfaceContainer ueIps = m_epc->AssignUeIpv4Address(ueDevs);
    for (uint32_t i = 0; i < m_cfg.nUe; ++i)
    {
        routing.GetStaticRouting(m_ueNodes.Get(i)->GetObject<Ipv4>())
            ->SetDefaultRoute(m_epc->GetUeDefaultGatewayAddress(), 1);
    }

    // Conexão inicial: cada UE ao gNB mais próximo em distância (não em
    // RSRP). Com sombreamento, essa célula pode não ser a melhor, e os
    // primeiros relatórios de medida corrigem isso com handovers logo no
    // início; por isso o --warmupTime. As interfaces X2 ligam todos os pares
    // de gNBs (19 x 18 / 2 = 171 enlaces), condição para o handover X2 entre
    // quaisquer vizinhas.
    m_nr->AttachToClosestGnb(ueDevs, gnbDevs);
    m_nr->AddX2Interface(m_gnbNodes);

    if (m_cfg.traffic)
    {
        // Perfis do nori-cmf.cc: 96 kb/s (60 %), 5 Mb/s (30 %), 24 Mb/s (10 %);
        // sessões de ~60 s separadas por ~20 s (a primeira começa depois de
        // uma pausa, como as tentativas de conexão do nori-cmf).
        //
        // O tráfego é UDP de descida, do host remoto para o UE: o que a
        // aplicação oferece (trace Tx do OnOff) e o que chega (trace Rx do
        // PacketSink) definem a satisfação. A aplicação OnOff começa no
        // estado desligado, então a primeira sessão de cada UE começa depois
        // de um OffTime, em torno de 20 s (desvio padrão de 3 s). As durações
        // seguem normais truncadas: Bound limita o desvio em torno da média.
        const uint16_t port = 9000;
        for (uint32_t i = 0; i < m_cfg.nUe; ++i)
        {
            PacketSinkHelper sink("ns3::UdpSocketFactory",
                                  InetSocketAddress(Ipv4Address::GetAny(), port));
            ApplicationContainer s = sink.Install(m_ueNodes.Get(i));
            // MakeBoundCallback com lambda sem captura (+[]): o ponteiro do
            // UE vai como primeiro argumento. Ponteiros para m_ues são
            // estáveis porque o vetor não muda de tamanho depois daqui.
            s.Get(0)->TraceConnectWithoutContext(
                "Rx",
                MakeBoundCallback(
                    +[](Ue* ue, Ptr<const Packet> p, const Address&) {
                        ue->rxBytes += p->GetSize();
                    },
                    &m_ues[i]));
            const double r = u->GetValue();
            const std::string rate = r < 0.6 ? "96kb/s" : (r < 0.9 ? "5Mb/s" : "24Mb/s");
            OnOffHelper onoff("ns3::UdpSocketFactory",
                              InetSocketAddress(ueIps.GetAddress(i), port));
            onoff.SetAttribute("DataRate", StringValue(rate));
            onoff.SetAttribute("PacketSize", UintegerValue(1200));
            onoff.SetAttribute(
                "OnTime",
                StringValue("ns3::NormalRandomVariable[Mean=60|Variance=225|Bound=55]"));
            onoff.SetAttribute(
                "OffTime",
                StringValue("ns3::NormalRandomVariable[Mean=20|Variance=9|Bound=15]"));
            ApplicationContainer c = onoff.Install(remoteHost);
            c.Start(Seconds(0.5));
            c.Get(0)->TraceConnectWithoutContext(
                "Tx",
                MakeBoundCallback(
                    +[](Ue* ue, Ptr<const Packet> p) { ue->txBytes += p->GetSize(); },
                    &m_ues[i]));
        }
    }
}

void
CmfLenaSimulation::ConnectTraces()
{
    // GetPhy(0): a PHY da única parte de banda. O SlotDataStats é disparado
    // uma vez por slot, para os slots de descida e de subida.
    for (Cell& c : m_cells)
    {
        c.dev->GetPhy(0)->TraceConnectWithoutContext(
            "SlotDataStats",
            MakeCallback(&CmfLenaSimulation::OnSlot, this));
    }
    // Os traces de handover e RLF são do RRC do UE, não do gNB: o UE é quem
    // sabe de onde saiu e para onde foi. O SINR guardado é o do último
    // controle de descida recebido (linear no trace, convertido para dB),
    // usado só para anotar os eventos.
    for (Ue& ue : m_ues)
    {
        Ptr<NrUeRrc> rrc = ue.dev->GetRrc();
        rrc->TraceConnectWithoutContext("HandoverStart",
                                        MakeCallback(&CmfLenaSimulation::OnHandoverStart, this));
        rrc->TraceConnectWithoutContext("HandoverEndOk",
                                        MakeCallback(&CmfLenaSimulation::OnHandoverEndOk, this));
        rrc->TraceConnectWithoutContext(
            "HandoverEndError",
            MakeCallback(&CmfLenaSimulation::OnHandoverEndError, this));
        rrc->TraceConnectWithoutContext("RadioLinkFailure",
                                        MakeCallback(&CmfLenaSimulation::OnRlf, this));
        ue.dev->GetPhy(0)->TraceConnectWithoutContext(
            "DlCtrlSinr",
            MakeBoundCallback(
                +[](Ue* u, uint16_t, uint16_t, double sinr, uint16_t) {
                    u->sinrDb = 10.0 * std::log10(std::max(sinr, 1e-12));
                },
                &ue));
    }
}

void
CmfLenaSimulation::OpenFiles()
{
    // Colunas compatíveis com os CSVs do nori-cmf.cc onde o significado é o
    // mesmo (ho, pp, rlf); kpi.csv é próprio deste cenário.
    SystemPath::MakeDirectories(m_cfg.outputDir);
    auto open = [&](std::ofstream& f, const std::string& name, const std::string& header) {
        f.open(m_cfg.outputDir + "/" + name);
        NS_ABORT_MSG_UNLESS(f.is_open(), "Cannot write " << m_cfg.outputDir << "/" << name);
        f << header << "\n";
    };
    open(m_hoFile, "ho.csv", "time,previous_bs,current_bs,user,conn_sinr,x,y");
    open(m_ppFile, "pp.csv", "time,bs,user,conn_sinr,x,y,since_last_ho");
    open(m_rlfFile, "rlf.csv", "time,bs,user,conn_sinr,x,y");
    open(m_kpiFile,
         "kpi.csv",
         "time,bs,prb_used_pct,active_ues,satisfaction,cio,hysteresis,ttt");
}

// ---------------------------------------------------------------------------
// Traces da pilha
// ---------------------------------------------------------------------------
//
// Os métodos abaixo são chamados pela própria pilha, no instante simulado do
// evento. Eles só acumulam: contam, anotam o CSV e enfileiram o evento para o
// CM. Toda conversão para KPI fica em CollectKpis().

void
CmfLenaSimulation::OnSlot(const SfnSf&,
                          uint32_t,
                          uint32_t usedReg,
                          uint32_t,
                          uint32_t availRb,
                          uint32_t availSym,
                          uint16_t,
                          uint16_t cellId)
{
    // usedReg: blocos de recurso x símbolos OFDM alocados a dados (e Msg3)
    // no slot. availRb x availSym: o total disponível para dados, já sem os
    // símbolos de controle. A razão dos dois somados no período é a
    // ocupação. Nos slots de subida o denominador conta inteiro, mas o
    // numerador só tem dados de subida: com tráfego só de descida a
    // ocupação fica limitada pela fração de slots DL do padrão TDD.
    if (Cell* c = CellById(cellId))
    {
        c->usedRe += usedReg;
        c->availRe += static_cast<uint64_t>(availRb) * availSym;
    }
}

void
CmfLenaSimulation::OnHandoverStart(uint64_t imsi, uint16_t cellId, uint16_t, uint16_t target)
{
    ++m_hoStart;
    Ue* ue = UeByImsi(imsi);
    Cell* source = CellById(cellId);
    Cell* dest = CellById(target);
    if (!ue || !source || !dest)
    {
        return;
    }
    const double now = Now();
    const Vector p = Position(*ue);
    // Atribuído à célula de origem, cuja histerese e TTT governaram a decisão.
    source->hoWindow.push_back(now);
    source->hoTotal++;
    m_hoFile << now << "," << source->id << "," << dest->id << "," << ue->id << ","
             << ue->sinrDb << "," << p.x << "," << p.y << "\n";
    AddCmEvent("{\"type\":\"handover\",\"time\":" + JsonNum(now) + ",\"user\":" +
               std::to_string(ue->id) + ",\"previousBs\":" + std::to_string(source->id) +
               ",\"currentBs\":" + std::to_string(dest->id) + ",\"connSinr\":" +
               JsonNum(std::isnan(ue->sinrDb) ? 0.0 : ue->sinrDb) + ",\"x\":" + JsonNum(p.x) +
               ",\"y\":" + JsonNum(p.y) + "}");
    // Ping-pong: o UE volta para a célula de onde saiu no handover anterior
    // em até --pingPongPeriod. É contado na célula de origem deste segundo
    // handover, a que "devolveu" o UE, como no nori-cmf.cc; é o sinal que o
    // MRO usa para aumentar histerese e TTT.
    if (ue->previousCell == dest->id && now - ue->lastHoTime <= m_cfg.pingPongPeriod)
    {
        source->ppWindow.push_back(now);
        source->ppTotal++;
        ++m_pingPongs;
        m_ppFile << now << "," << dest->id << "," << ue->id << "," << ue->sinrDb << "," << p.x
                 << "," << p.y << "," << now - ue->lastHoTime << "\n";
    }
    ue->previousCell = source->id;
    ue->lastHoTime = now;
}

void
CmfLenaSimulation::OnHandoverEndOk(uint64_t, uint16_t, uint16_t)
{
    ++m_hoOk;
}

void
CmfLenaSimulation::OnHandoverEndError(uint64_t, uint16_t, uint16_t)
{
    ++m_hoError;
}

void
CmfLenaSimulation::OnRlf(uint64_t imsi, uint16_t cellId, uint16_t)
{
    // A detecção de RLF (NrUePhy::EnableRlfDetection, ligada em main())
    // segue o procedimento do 3GPP: indicações de fora de sincronismo
    // consecutivas disparam o temporizador T310, cuja expiração é a falha.
    ++m_rlfs;
    Ue* ue = UeByImsi(imsi);
    Cell* c = CellById(cellId);
    if (!ue || !c)
    {
        return;
    }
    const double now = Now();
    const Vector p = Position(*ue);
    c->rlfWindow.push_back(now);
    c->rlfTotal++;
    m_rlfFile << now << "," << c->id << "," << ue->id << "," << ue->sinrDb << "," << p.x << ","
              << p.y << "\n";
    AddCmEvent("{\"type\":\"rlf\",\"time\":" + JsonNum(now) + ",\"user\":" +
               std::to_string(ue->id) + ",\"currentBs\":" + std::to_string(c->id) +
               ",\"connSinr\":" + JsonNum(std::isnan(ue->sinrDb) ? 0.0 : ue->sinrDb) +
               ",\"x\":" + JsonNum(p.x) + ",\"y\":" + JsonNum(p.y) + "}");
}

// ---------------------------------------------------------------------------
// KPIs
// ---------------------------------------------------------------------------
//
// CollectKpis() fecha um período de --kpiPeriod: transforma os contadores
// acumulados pelos traces em KPIs, grava kpi.csv, atualiza as médias do
// resumo e dispara o reporte ao CM. As indicações KPM (SendKpmIndication)
// leem os KPIs do último período fechado; não recalculam nada.

void
CmfLenaSimulation::CollectKpis()
{
    const double now = Now();
    // Satisfação: para cada UE conectado (CONNECTED_NORMALLY, ou seja, fora
    // de handover e de restabelecimento) e com tráfego oferecido no período,
    // a razão entre bytes recebidos e oferecidos, limitada a 1 (bytes
    // enfileirados num período podem chegar no seguinte). A média por
    // célula é a dos seus UEs ativos.
    std::vector<uint32_t> active(N_BS, 0);
    std::vector<double> satis(N_BS, 0.0);
    for (Ue& ue : m_ues)
    {
        Ptr<NrUeRrc> rrc = ue.dev->GetRrc();
        const bool connected = rrc->GetState() == NrUeRrc::CONNECTED_NORMALLY;
        Cell* serving = connected ? CellById(rrc->GetCellId()) : nullptr;
        ue.cellIdx = serving ? static_cast<int32_t>(serving - m_cells.data()) : -1;
        ue.active = serving && ue.txBytes > 0;
        ue.satisfaction =
            ue.active ? std::min(1.0, static_cast<double>(ue.rxBytes) / ue.txBytes) : 0.0;
        if (ue.active)
        {
            active[ue.cellIdx]++;
            satis[ue.cellIdx] += ue.satisfaction;
        }
        ue.txBytes = 0;
        ue.rxBytes = 0;
    }
    // Ocupação de PRBs por célula, na escala de 0 a PRB_SCALE, e uma linha
    // de kpi.csv por célula com os parâmetros de handover em vigor. Uma
    // célula sem UE ativo grava "nan" na satisfação.
    double satisSum = 0.0;
    uint32_t activeSum = 0;
    double utilSum = 0.0;
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        Cell& c = m_cells[b];
        c.prbUsed = c.availRe ? static_cast<uint32_t>(std::lround(
                                    PRB_SCALE * static_cast<double>(c.usedRe) / c.availRe))
                              : 0;
        c.usedRe = 0;
        c.availRe = 0;
        const CellHoParams& hp = g_cellParams[c.nrCellId];
        m_kpiFile << now << "," << c.id << "," << c.prbUsed << "," << active[b] << ","
                  << (active[b] ? satis[b] / active[b] : std::nan("")) << "," << hp.cioDb << ","
                  << hp.hysteresisDb << "," << hp.tttS << "\n";
        satisSum += satis[b];
        activeSum += active[b];
        utilSum += c.prbUsed;
    }
    // Médias do resumo, só depois do aquecimento: a ocupação média das 19
    // células e a satisfação média por UE ativo (não por célula).
    if (now >= m_cfg.warmupTime)
    {
        m_utilAcc += utilSum / N_BS;
        m_utilSamples++;
        if (activeSum > 0)
        {
            m_satisAcc += satisSum / activeSum;
            m_satisSamples++;
        }
    }
    ReportToCm();
    for (std::ofstream* f : {&m_hoFile, &m_ppFile, &m_rlfFile, &m_kpiFile})
    {
        f->flush(); // a pilha pode abortar: guarda o que já foi medido
    }
    if (now + m_cfg.kpiPeriod <= m_cfg.simTime + 1e-9)
    {
        Simulator::Schedule(Seconds(m_cfg.kpiPeriod), &CmfLenaSimulation::CollectKpis, this);
    }
}

void
CmfLenaSimulation::Progress()
{
    // A razão tempo simulado / tempo real é o número a observar: abaixo de
    // 1, a RIC vê a rede mais lenta do que ela é.
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - m_wallStart).count();
    const double now = Now();
    std::cout << "t=" << now << " s simulados, " << std::lround(wall) << " s reais ("
              << std::setprecision(3) << (wall > 0 ? now / wall : 0) << std::setprecision(6)
              << "x tempo real), HO " << m_hoOk << "/" << m_hoStart << " (erro " << m_hoError
              << "), ping-pong " << m_pingPongs << ", RLF " << m_rlfs << std::endl;
    if (now + m_cfg.progressEvery <= m_cfg.simTime + 1e-9)
    {
        Simulator::Schedule(Seconds(m_cfg.progressEvery), &CmfLenaSimulation::Progress, this);
    }
}

// ---------------------------------------------------------------------------
// Relatórios ao Conflict Manager
// ---------------------------------------------------------------------------
//
// Mesmo formato do nori-cmf.cc. O CM recebe da RAN o que só ela sabe e o
// grava nos CSVs de resultado do experimento:
//
//   POST /ric/v1/cmf/results/events   lote de eventos de handover e RLF
//   POST /ric/v1/cmf/results/samples  disponibilidade por célula e
//                                     satisfação média, uma vez por período
//   POST /ric/v1/cmf/pmdata           dados de PM por célula (ImCD1), que o
//                                     CM usa para avaliar o efeito das
//                                     decisões dos xApps
//
// Os eventos são acumulados e enviados em lote a cada período (ou antes, se
// passarem de 1 MiB), para não gerar um POST por handover.

void
CmfLenaSimulation::AddCmEvent(const std::string& json)
{
    if (!m_cm.Enabled())
    {
        return;
    }
    if (!m_cmEvents.empty())
    {
        m_cmEvents += ",";
    }
    m_cmEvents += json;
    if (m_cmEvents.size() > (1u << 20))
    {
        FlushCmEvents();
    }
}

void
CmfLenaSimulation::FlushCmEvents()
{
    if (m_cmEvents.empty())
    {
        return;
    }
    m_cm.Post("/ric/v1/cmf/results/events", "[" + m_cmEvents + "]");
    m_cmEvents.clear();
}

void
CmfLenaSimulation::ReportToCm()
{
    if (!m_cm.Enabled())
    {
        return;
    }
    const double now = Now();
    FlushCmEvents();
    std::vector<uint32_t> active(N_BS, 0);
    std::vector<double> satis(N_BS, 0.0);
    double total = 0.0;
    uint32_t totalActive = 0;
    for (const Ue& ue : m_ues)
    {
        if (ue.active)
        {
            active[ue.cellIdx]++;
            satis[ue.cellIdx] += ue.satisfaction;
            total += ue.satisfaction;
            totalActive++;
        }
    }
    // Amostra do período: disponibilidade = 1 - ocupação, por célula (a
    // grandeza dos CSVs "availability" do artigo), e satisfação média dos
    // UEs ativos, omitida quando não há nenhum.
    std::ostringstream sample;
    sample << "{\"time\":" << JsonNum(now) << ",\"cells\":[";
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        sample << (b ? "," : "") << "{\"id\":" << m_cells[b].id << ",\"availability\":"
               << JsonNum(1.0 - static_cast<double>(m_cells[b].prbUsed) / PRB_SCALE) << "}";
    }
    sample << "]";
    if (totalActive > 0)
    {
        sample << ",\"satisfaction\":" << JsonNum(total / totalActive);
    }
    sample << "}";
    m_cm.Post("/ric/v1/cmf/results/samples", sample.str());

    if (!m_cfg.cmPmData)
    {
        return;
    }
    // Dados de PM no formato de evento perfStream (estilo VES), um por
    // célula com UE ativo. O timestamp é de relógio de parede: é com ele que
    // o CM alinha os dados de PM às decisões dos xApps.
    const std::string ts = WallClockRfc3339();
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        if (active[b] == 0)
        {
            continue;
        }
        char eventId[32];
        std::snprintf(eventId,
                      sizeof(eventId),
                      "Perf%08llu",
                      static_cast<unsigned long long>(++m_pmEventId));
        const long permille = std::lround(1000.0 * satis[b] / active[b]);
        std::ostringstream pm;
        pm << "{\"source\":{\"name\":\"gNB-" << m_cells[b].id << "\",\"id\":\"" << m_cells[b].id
           << "\"},\"event\":{\"id\":\"" << eventId << "\",\"timestamp\":\"" << ts
           << "\",\"type\":\"perfStream\",\"data\":{\"attributes\":["
           << "{\"name\":\"QoS.MeanUeSatisfactionPermille\",\"value\":\"" << permille << "\"},"
           << "{\"name\":\"RRU.PrbUsedDl\",\"value\":\"" << m_cells[b].prbUsed << "\"}]}}}";
        m_cm.Post("/ric/v1/cmf/pmdata", pm.str());
    }
}

// ---------------------------------------------------------------------------
// Interface E2
// ---------------------------------------------------------------------------
//
// Mesmos nós, funções e medidas do nori-cmf.cc. Cada célula é um nó E2
// independente (ns3::E2Termination do módulo NORI, sobre o e2sim), com
// gNB-ID igual ao id da grade. O ciclo de vida é o da O-RAN WG3:
//
//   1. E2 Setup: o nó conecta ao e2term por SCTP e anuncia as funções RAN
//      KPM (200) e RIC Control (300);
//   2. RIC Subscription: um xApp subscreve a função KPM; a partir daí a
//      célula manda uma RIC Indication por período a cada subscrição;
//   3. RIC Control: um xApp, via Conflict Manager, pede a mudança de um
//      parâmetro RAN; o nó aplica e o e2sim responde com o ACK (o CM espera
//      por ele no modo awaitAck).
//
// Os callbacks do e2sim rodam nas threads dele. O padrão usado em todos é:
// decodificar o PDU na própria thread do e2sim e agendar o efeito com
// Simulator::ScheduleWithContext(…, Seconds(0), …), que o
// RealtimeSimulatorImpl executa na thread do simulador no instante atual.

void
CmfLenaSimulation::SetupE2Terminations()
{
    if (!m_cfg.useE2)
    {
        return;
    }
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        Cell& c = m_cells[b];
        // Porta local distinta por célula (base + id), para que cada
        // associação SCTP tenha o seu próprio par de portas.
        c.e2Term = CreateObject<E2Termination>(m_cfg.ricIp,
                                               m_cfg.ricPort,
                                               static_cast<uint16_t>(m_cfg.e2LocalPort + c.id),
                                               std::to_string(c.id),
                                               PLMN_ID);
        Ptr<KpmFunctionDescription> kpmFd = Create<KpmFunctionDescription>();
        c.e2Term->RegisterKpmCallbackToE2Sm(
            RAN_FUNCTION_KPM,
            kpmFd,
            std::bind(&CmfLenaSimulation::KpmSubscriptionCallback, this, b, std::placeholders::_1));
        Ptr<RicControlFunctionDescription> ricFd = Create<RicControlFunctionDescription>();
        c.e2Term->RegisterSmCallbackToE2Sm(
            RAN_FUNCTION_RC,
            ricFd,
            std::bind(&CmfLenaSimulation::RicControlCallback, this, b, std::placeholders::_1));
        // Espaçadas em tempo de relógio, antes de Simulator::Run (o e2term
        // aceita uma associação SCTP por evento do epoll).
        if (b > 0 && m_cfg.e2StartSpacingMs > 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_cfg.e2StartSpacingMs));
        }
        c.e2Term->Start();
    }
}

void
CmfLenaSimulation::KpmSubscriptionCallback(uint32_t idx, E2AP_PDU_t* pdu)
{
    E2Termination::RicSubscriptionRequest_rval_s params =
        m_cells[idx].e2Term->ProcessRicSubscriptionRequest(pdu);
    // O callback roda na thread do e2sim; volta para a thread do simulador.
    Simulator::ScheduleWithContext(1,
                                   Seconds(0),
                                   &CmfLenaSimulation::AddKpmSubscription,
                                   this,
                                   idx,
                                   params);
}

void
CmfLenaSimulation::AddKpmSubscription(uint32_t idx,
                                      E2Termination::RicSubscriptionRequest_rval_s params)
{
    // Uma nova subscrição (outro xApp, ou o mesmo depois de reiniciar)
    // entra no mapa; o laço de indicações só é iniciado na primeira, para
    // não haver dois laços na mesma célula.
    Cell& c = m_cells[idx];
    c.e2Subs[params.actionId] = params;
    if (!c.e2Subscribed)
    {
        c.e2Subscribed = true;
        SendKpmIndication(idx);
    }
}

void
CmfLenaSimulation::SendKpmIndication(uint32_t idx)
{
    Cell& c = m_cells[idx];
    if (!c.e2Subscribed || c.e2Term == nullptr)
    {
        return;
    }
    const double now = Now();
    // Contagens de mobilidade na janela do MRO (--mroWindow): o xApp calcula
    // as razões de ping-pong e de RLF sobre os handovers da janela.
    PruneWindow(c.hoWindow, now);
    PruneWindow(c.ppWindow, now);
    PruneWindow(c.rlfWindow, now);
    uint32_t activeUes = 0;
    double satisSum = 0.0;
    for (const Ue& ue : m_ues)
    {
        if (ue.active && ue.cellIdx == static_cast<int32_t>(idx))
        {
            activeUes++;
            satisSum += ue.satisfaction;
        }
    }
    const CellHoParams& hp = g_cellParams[c.nrCellId];

    // Cabeçalho da indicação (E2SM-KPM): PLMN, gNB e célula, com o instante
    // simulado em milissegundos.
    KpmIndicationHeader::KpmRicIndicationHeaderValues headerValues;
    headerValues.m_plmId = PLMN_ID;
    headerValues.m_gnbId = std::to_string(c.id);
    headerValues.m_nrCellId = c.id;
    headerValues.m_timestamp = static_cast<uint64_t>(Simulator::Now().GetMilliSeconds());
    auto header =
        Create<KpmIndicationHeader>(KpmIndicationHeader::GlobalE2nodeType::gNB, headerValues);

    // Contêiner de PM do O-DU: relatório de recursos da célula (PRBs usados
    // e disponíveis), na estrutura que o service model KPM do NORI exige.
    auto qciReport = Create<EpcDuPmContainer>();
    qciReport->m_qci = 1;
    qciReport->m_dlPrbUsage = static_cast<long>(c.prbUsed);
    qciReport->m_ulPrbUsage = 0;
    auto servedPlmn = Create<ServedPlmnPerCell>();
    servedPlmn->m_plmId = PLMN_ID;
    servedPlmn->m_nrCellId = c.id;
    servedPlmn->m_perQciReportItems.insert(qciReport);
    auto cellReport = Create<CellResourceReport>();
    cellReport->m_plmId = PLMN_ID;
    cellReport->m_nrCellId = c.id;
    cellReport->dlAvailablePrbs = PRB_SCALE;
    cellReport->ulAvailablePrbs = PRB_SCALE;
    cellReport->m_servedPlmnPerCellItems.insert(servedPlmn);
    auto duValues = Create<ODuContainerValues>();
    duValues->m_cellResourceReportItems.insert(cellReport);

    // Medidas nomeadas da célula, as que os xApps de fato leem. As
    // primeiras seguem a nomenclatura do 3GPP TS 28.552; as de prefixo MLB.,
    // MRO. e QoS. são do experimento e expõem o estado atual dos parâmetros
    // de handover, para que cada xApp veja também o que o outro decidiu.
    auto cellItems = Create<MeasurementItemList>();
    cellItems->AddItem<long>("RRU.PrbUsedDl", static_cast<long>(c.prbUsed));
    cellItems->AddItem<long>("RRU.PrbAvailDl", static_cast<long>(PRB_SCALE));
    cellItems->AddItem<long>("DRB.MeanActiveUeDl", static_cast<long>(activeUes));
    cellItems->AddItem<long>("HO.TotNbrOut", static_cast<long>(c.hoWindow.size()));
    cellItems->AddItem<long>("HO.PingPongNbrOut", static_cast<long>(c.ppWindow.size()));
    cellItems->AddItem<long>("RRC.ReEstabAtt.RLF", static_cast<long>(c.rlfWindow.size()));
    cellItems->AddItem<long>("MLB.CioMilliDb", std::lround(hp.cioDb * 1000.0));
    cellItems->AddItem<long>("MRO.HysteresisMilliDb", std::lround(hp.hysteresisDb * 1000.0));
    cellItems->AddItem<long>("MRO.TimeToTriggerMs", std::lround(hp.tttS * 1000.0));
    cellItems->AddItem<long>("QoS.MeanUeSatisfactionPermille",
                             activeUes ? std::lround(1000.0 * satisSum / activeUes) : 0L);

    KpmIndicationMessage::KpmIndicationMessageValues msgValues;
    msgValues.m_cellObjectId = "NRCellDU_" + std::to_string(c.id);
    msgValues.m_pmContainerValues = duValues;
    msgValues.m_cellMeasurementItems = cellItems;
    auto message = Create<KpmIndicationMessage>(msgValues);

    // Uma RIC Indication por subscrição, com os identificadores dela
    // (requestor, instance, função, ação): é por eles que o e2term encaminha
    // a indicação ao xApp certo.
    for (const auto& [actionId, sp] : c.e2Subs)
    {
        auto* pdu = new E2AP_PDU;
        encoding::generate_e2apv1_indication_request_parameterized(pdu,
                                                                  sp.requestorId,
                                                                  sp.instanceId,
                                                                  sp.ranFuncionId,
                                                                  sp.actionId,
                                                                  1,
                                                                  (uint8_t*)header->m_buffer,
                                                                  header->m_size,
                                                                  (uint8_t*)message->m_buffer,
                                                                  message->m_size);
        c.e2Term->SendE2Message(pdu);
        delete pdu;
    }
    if (now + m_cfg.e2Periodicity <= m_cfg.simTime + 1e-9)
    {
        Simulator::ScheduleWithContext(1,
                                       Seconds(m_cfg.e2Periodicity),
                                       &CmfLenaSimulation::SendKpmIndication,
                                       this,
                                       idx);
    }
}

void
CmfLenaSimulation::RicControlCallback(uint32_t idx, E2AP_PDU_t* pdu)
{
    // E2SM-RC Format1: 1 = HOMeasurementOffset (CIO), 2 = HOHysteresis,
    // 3 = HOTimeToTrigger, em mili-unidades (mili-dB, ms).
    //
    // Uma RIC Control pode trazer vários parâmetros; cada um vira uma
    // ControlDecision. Tipos e IDs desconhecidos são ignorados com aviso, e
    // não derrubam a simulação: um xApp com defeito não deve abortar a RAN.
    Ptr<RicControlMessage> msg = Create<RicControlMessage>(pdu);
    for (const RANParameterItem& item : msg->m_valuesExtracted)
    {
        if (item.m_valueType != RANParameterItem::ValueType::Int || item.m_id < 1 ||
            item.m_id > 3)
        {
            NS_LOG_WARN("Ignoring RAN parameter id " << item.m_id);
            continue;
        }
        ControlDecision d{m_cells[idx].id, static_cast<int>(item.m_id), item.m_valueInt / 1000.0};
        Simulator::ScheduleWithContext(1, Seconds(0), &CmfLenaSimulation::ApplyDecision, this, d);
    }
}

void
CmfLenaSimulation::ApplyDecision(ControlDecision d)
{
    // Basta escrever na tabela: o algoritmo de handover lê os valores no
    // próximo relatório de medida (em até 120 ms) e o kpi.csv os registra no
    // próximo período. Nenhum valor é validado aqui; limites e conflitos são
    // responsabilidade dos xApps e do CM.
    CellHoParams& hp = g_cellParams[m_cells[d.cellId - 1].nrCellId];
    switch (d.parameter)
    {
    case 1:
        hp.cioDb = d.value;
        break;
    case 2:
        hp.hysteresisDb = d.value;
        break;
    case 3:
        hp.tttS = d.value;
        break;
    }
    NS_LOG_INFO("Cell " << d.cellId << ": parameter " << d.parameter << " = " << d.value);
}

// ---------------------------------------------------------------------------
// Execução e resumo
// ---------------------------------------------------------------------------

void
CmfLenaSimulation::WriteSummary()
{
    // "triggered" conta os pedidos dos algoritmos; "started" os que o RRC do
    // UE de fato iniciou. A diferença revela preparações X2 recusadas.
    std::ofstream f(m_cfg.outputDir + "/summary.txt");
    std::ostringstream s;
    s << "nori-cmf-5gLena: " << N_BS << " gNBs, " << m_cfg.nUe << " UEs, "
      << m_cfg.channelModel << "/" << m_cfg.scenario << ", " << m_cfg.simTime << " s\n"
      << "Handovers ok/started/error: " << m_hoOk << "/" << m_hoStart << "/" << m_hoError
      << " (triggered " << g_hoTriggered << ")\n"
      << "Ping-pongs: " << m_pingPongs << "\nRLFs: " << m_rlfs << "\n"
      << "Mean PRB use after warm-up [%]: "
      << (m_utilSamples ? m_utilAcc / m_utilSamples : std::nan("")) << "\n"
      << "Mean satisfaction after warm-up: "
      << (m_satisSamples ? m_satisAcc / m_satisSamples : std::nan("")) << "\n";
    if (!m_cfg.cmUrl.empty()) // m_cm já foi parado: Enabled() é falso
    {
        s << "Requests to the CM sent/lost: " << m_cm.Sent() << " / " << m_cm.Failed() << "\n";
    }
    f << s.str();
    std::cout << s.str();
}

void
CmfLenaSimulation::Run()
{
    std::cout << "nori-cmf-5gLena: " << N_BS << " gNBs, " << m_cfg.nUe << " UEs, "
              << m_cfg.channelModel << "/" << m_cfg.scenario << ", " << m_cfg.frequency / 1e9
              << " GHz, " << m_cfg.bandwidth / 1e6 << " MHz, " << m_cfg.simTime
              << " s, E2 " << (m_cfg.useE2 ? m_cfg.ricIp : std::string("off")) << std::endl;
    m_wallStart = std::chrono::steady_clock::now();
    Simulator::Stop(Seconds(m_cfg.simTime));
    Simulator::Run();
    // Depois de Run(): envia os últimos eventos e espera a fila do CM
    // esvaziar (Stop() bloqueia até lá), para que os contadores do resumo
    // sejam finais.
    FlushCmEvents();
    m_cm.Stop();
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - m_wallStart).count();
    std::cout << "FIM: " << m_cfg.simTime << " s simulados em " << std::lround(wall)
              << " s reais (" << m_cfg.simTime / wall << "x tempo real)" << std::endl;
    WriteSummary();
    Simulator::Destroy();
}

} // namespace

// ---------------------------------------------------------------------------
// Programa principal
// ---------------------------------------------------------------------------

/// Lê as opções, ajusta os padrões globais da pilha, escolhe o simulador
/// (tempo real com E2, de eventos discretos sem) e roda o cenário.
///
/// Dois padrões do 5G-LENA são alterados para todo o programa: o buffer de
/// transmissão do RLC UM sobe para 10 MiB, para que os perfis de 24 Mb/s não
/// percam pacotes no RLC antes de a rádio ter chance de escoá-los; e a
/// detecção de RLF na PHY do UE, sem a qual o trace RadioLinkFailure nunca
/// dispara, é ligada explicitamente (já é o padrão no 5G-LENA 3.3, mas o
/// cenário não deve depender disso).
int
main(int argc, char* argv[])
{
    LenaConfig cfg;
    CommandLine cmd(__FILE__);
    cmd.AddValue("simTime", "Tempo simulado [s]", cfg.simTime);
    cmd.AddValue("warmupTime", "Descartado das médias finais [s]", cfg.warmupTime);
    cmd.AddValue("kpiPeriod", "Período de KPIs e de reporte ao CM [s]", cfg.kpiPeriod);
    cmd.AddValue("rngRun", "Execução do gerador aleatório", cfg.rngRun);
    cmd.AddValue("outputDir", "Diretório dos CSVs", cfg.outputDir);
    cmd.AddValue("nUe", "Número de UEs (38 = 2 por célula)", cfg.nUe);
    cmd.AddValue("isd", "Distância entre sítios [m]", cfg.isd);
    cmd.AddValue("frequency", "Frequência central [Hz]", cfg.frequency);
    cmd.AddValue("bandwidth", "Largura de banda [Hz]", cfg.bandwidth);
    cmd.AddValue("numerology", "Numerologia NR", cfg.numerology);
    cmd.AddValue("txPower", "Potência do gNB [dBm]", cfg.txPowerDbm);
    cmd.AddValue("channelModel", "TwoRay (rápido), ThreeGpp ou NYU", cfg.channelModel);
    cmd.AddValue("tddPattern", "Padrão TDD dos slots (sem S/F: ver o cabeçalho)", cfg.tddPattern);
    cmd.AddValue("scenario", "Cenário 3GPP (UMa, UMi, RMa...)", cfg.scenario);
    cmd.AddValue("shadowing", "Sombreamento no pathloss", cfg.shadowing);
    cmd.AddValue("traffic", "Tráfego DL", cfg.traffic);
    cmd.AddValue("defaultCio", "CIO inicial [dB]", cfg.defaultCio);
    cmd.AddValue("defaultHysteresis", "Histerese inicial [dB]", cfg.defaultHysteresis);
    cmd.AddValue("defaultTtt", "TTT inicial [s]", cfg.defaultTtt);
    cmd.AddValue("pingPongPeriod", "Janela de ping-pong [s]", cfg.pingPongPeriod);
    cmd.AddValue("useE2", "Conecta as células à Near-RT RIC", cfg.useE2);
    cmd.AddValue("ipE2TermRic", "IP do e2term", cfg.ricIp);
    cmd.AddValue("e2StartSpacing", "Intervalo entre as conexões E2 [ms]", cfg.e2StartSpacingMs);
    cmd.AddValue("cmUrl", "REST do Conflict Manager (http:// ou https://)", cfg.cmUrl);
    cmd.AddValue("cmTlsCert", "https: certificado do cliente (PEM)", cfg.cmTlsCert);
    cmd.AddValue("cmTlsKey", "https: chave do cliente (PEM)", cfg.cmTlsKey);
    cmd.AddValue("cmTlsCa", "https: CA do certificado do CM (PEM)", cfg.cmTlsCa);
    cmd.AddValue("cmTlsServerName", "https: nome no certificado do CM", cfg.cmTlsServerName);
    cmd.AddValue("cmPmData", "Também envia PM data por célula ao CM", cfg.cmPmData);
    cmd.AddValue("progressEvery", "Intervalo do progresso [s simulados]", cfg.progressEvery);
    cmd.Parse(argc, argv);
    if (cfg.warmupTime >= cfg.simTime)
    {
        cfg.warmupTime = 0.0;
    }

    RngSeedManager::SetRun(cfg.rngRun);
    Config::SetDefault("ns3::NrRlcUm::MaxTxBufferSize", UintegerValue(10 * 1024 * 1024));
    Config::SetDefault("ns3::NrUePhy::EnableRlfDetection", BooleanValue(true));
    if (cfg.useE2)
    {
        // Com a RIC o relógio importa; a pilha completa roda atrasada em
        // relação a ele (BestEffort), sem perder eventos.
        GlobalValue::Bind("SimulatorImplementationType",
                          StringValue("ns3::RealtimeSimulatorImpl"));
    }

    CmfLenaSimulation sim(cfg);
    sim.Setup();
    sim.Run();
    return 0;
}
