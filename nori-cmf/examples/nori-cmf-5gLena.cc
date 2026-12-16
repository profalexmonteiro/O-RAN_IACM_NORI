/* -*-  Mode: C++; c-file-style: "gnu"; indent-tabs-mode:nil; -*- */

// SPDX-License-Identifier: GPL-2.0-only

/**
 * @ingroup examples
 * @file nori-cmf-5gLena.cc
 * @brief Cenário do nori-cmf (19 células, MRO/MLB disputando a fronteira de
 * handover) sobre a pilha completa do 5G-LENA: PHY, MAC, RLC, PDCP, RRC, X2 e
 * EPC, em vez do modelo analítico calibrado do nori-cmf.cc.
 *
 * Mesma geometria (fileiras de 3-4-5-4-3, ISD 1200 m, células 1 a 19 na mesma
 * ordem), mesmos nós E2 (função KPM 200 e RIC Control 300, mesmos nomes de
 * medida e IDs de parâmetro RAN) e o mesmo reporte ao Conflict Manager
 * (--cmUrl, também https com mTLS). Os xApps MRO/MLB e o CM funcionam sem
 * mudança. O que muda é de onde vêm os números: ocupação de PRBs, SINR,
 * vazão, handovers e falhas de enlace saem da própria pilha.
 *
 * Os resultados não são comparáveis valor a valor com os CSVs do artigo de
 * referência: este cenário valida o comportamento do laço RIC/CM num modelo de
 * RAN mais realista, em escala reduzida.
 *
 * DESEMPENHO: a pilha completa não acompanha o tempo real nesta escala
 * (medido com 2 s simulados, sem tráfego, canal TwoRay: 1 UE 0,52x, 19 UEs
 * 0,19x, 60 UEs 0,04x do tempo real; com o canal ThreeGpp, cerca de 4x mais
 * lento). Com E2, o simulador de tempo real roda atrasado (BestEffort): a RIC
 * recebe as indicações KPM mais espaçadas em tempo de relógio, e as RIC
 * Control são aplicadas no instante simulado em que chegam. Use poucos UEs
 * (padrão 38, 2 por célula) e tempos curtos. Com 380 UEs a conexão
 * simultânea de todos falha no RRC do 5G-LENA (RNTI 0).
 *
 * Handover: o NrHelper do 5G-LENA 3.3 guarda o tipo de algoritmo de handover
 * mas não o instancia, e o A3 nativo fixa histerese e TTT nos UEs. Aqui cada
 * gNB recebe um NoriA3CioHandoverAlgorithm, ligado à mão ao RRC: os UEs
 * reportam o RSRP da servidora e das vizinhas a cada 120 ms (evento A3 com
 * offset -15 dB, repetido) e o gNB avalia o A3 com os valores *atuais* da
 * célula (Mn + CIOn > Ms + CIOs + Hys durante o TTT), a regra do nori-cmf.cc.
 * O TTT tem resolução de 120 ms (intervalo dos relatórios).
 *
 * Duplexação: TDD com o padrão DL|DL|DL|UL|UL|... (--tddPattern). Com o
 * padrão do 5G-LENA (F|F|..., slots flexíveis), o UE half-duplex recebe,
 * durante um handover, ordem de transmitir controle de subida enquanto recebe
 * dados, e a simulação aborta ("Cannot TX while RX"). FDD com duas partes de
 * banda também falha, no RRC (reconfiguração fora de ordem com 19 células).
 *
 * KPIs, por período de --kpiPeriod:
 *  - ocupação de PRBs: REs de dados usados / REs disponíveis (trace
 *    SlotDataStats da PHY), em porcentagem (RRU.PrbUsedDl, de 0 a 100, com
 *    RRU.PrbAvailDl = 100, a mesma escala do nori-cmf);
 *  - satisfação do UE: bytes recebidos / bytes oferecidos pela aplicação no
 *    período, para os UEs conectados com sessão ativa;
 *  - handovers (HandoverStart), ping-pongs (volta à célula anterior em até
 *    --pingPongPeriod) e RLFs (RadioLinkFailure) atribuídos à célula de origem.
 * Sem controle de admissão: não há bloqueio de chamada (cb).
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

/// Número de estações base (fileiras de 3-4-5-4-3), como no nori-cmf.cc.
constexpr uint32_t N_BS = 19;
/// Escala da ocupação reportada (porcentagem), a mesma do nori-cmf.cc.
constexpr uint32_t PRB_SCALE = 100;
const std::string PLMN_ID = "111";
constexpr long RAN_FUNCTION_KPM = 200;
constexpr long RAN_FUNCTION_RC = 300;

/// Parâmetros de handover de uma célula, alteráveis em tempo de execução.
struct CellHoParams
{
    double cioDb{0.0};
    double hysteresisDb{1.0};
    double tttS{0.08};
};

/// Parâmetros por cellId, lidos pelos algoritmos de handover de todos os gNBs
/// (o A3 da servidora usa o CIO das vizinhas).
std::map<uint16_t, CellHoParams> g_cellParams;

uint64_t g_hoTriggered = 0;

// Copiado do nori-cmf.cc (CmTlsConfig, CmReporter, JsonNum, WallClockRfc3339).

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

/**
 * A3 avaliado no gNB com CIO, histerese e TTT da célula, lidos a cada
 * relatório de medida (podem mudar durante a simulação).
 */
class NoriA3CioHandoverAlgorithm : public NrHandoverAlgorithm
{
  public:
    NoriA3CioHandoverAlgorithm();
    ~NoriA3CioHandoverAlgorithm() override;
    static TypeId GetTypeId();

    void SetNrHandoverManagementSapUser(NrHandoverManagementSapUser* s) override;
    NrHandoverManagementSapProvider* GetNrHandoverManagementSapProvider() override;

    /// Célula servida por este gNB.
    void SetCellId(uint16_t cellId)
    {
        m_cellId = cellId;
    }

    friend class MemberNrHandoverManagementSapProvider<NoriA3CioHandoverAlgorithm>;

  protected:
    void DoInitialize() override;
    void DoDispose() override;
    void DoReportUeMeas(uint16_t rnti, NrRrcSap::MeasResults measResults) override;

  private:
    /// Candidata ao A3 de um UE e desde quando a condição vale.
    struct Pending
    {
        uint16_t target{0};
        Time since;
    };

    uint16_t m_cellId{0};
    std::vector<uint8_t> m_measIds;
    std::map<uint16_t, Pending> m_pending; //!< por RNTI
    NrHandoverManagementSapUser* m_sapUser{nullptr};
    NrHandoverManagementSapProvider* m_sapProvider{nullptr};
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
    if (std::find(m_measIds.begin(), m_measIds.end(), mr.measId) == m_measIds.end())
    {
        return;
    }
    const CellHoParams& serving = g_cellParams[m_cellId];
    const double servingQ =
        nr::EutranMeasurementMapping::RsrpRange2Dbm(mr.measResultPCell.rsrpResult) +
        serving.cioDb;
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
    if (best == 0 || bestQ <= servingQ + serving.hysteresisDb)
    {
        m_pending.erase(rnti);
        return;
    }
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

/// Configuração do cenário (linha de comando).
struct LenaConfig
{
    double simTime{120.0};
    double warmupTime{20.0};
    double kpiPeriod{1.0};
    uint32_t rngRun{1};
    std::string outputDir{"cmf-5glena-output"};
    uint32_t nUe{38};
    double isd{1200.0};
    double frequency{2.1e9};
    double bandwidth{20e6};
    uint16_t numerology{0};
    double txPowerDbm{46.0};
    double bsHeight{25.0};
    double ueHeight{1.5};
    std::string channelModel{"TwoRay"};
    /// Padrão TDD só com slots DL e UL: nenhum slot mistura dados de descida
    /// com controle de subida (os slots S e F misturam), e o UE half-duplex
    /// não recebe ordem de transmitir enquanto recebe, mesmo de duas células
    /// durante um handover ("Cannot TX while RX" com o padrão F|F|...).
    std::string tddPattern{"DL|DL|DL|UL|UL|DL|DL|DL|UL|UL|"};
    std::string scenario{"UMa"};
    bool shadowing{true};
    double pedestrianShare{0.8};
    double pedestrianSpeed{5.0};
    double vehicleSpeed{25.0};
    bool traffic{true};
    double defaultCio{0.0};
    double defaultHysteresis{1.0};
    double defaultTtt{0.08};
    double pingPongPeriod{10.0};
    double mroWindow{240.0};
    bool useE2{true};
    std::string ricIp{"10.244.0.108"};
    uint16_t ricPort{36422};
    uint16_t e2LocalPort{38470};
    uint32_t e2StartSpacingMs{500};
    double e2Periodicity{1.0};
    std::string cmUrl;
    std::string cmTlsCert;
    std::string cmTlsKey;
    std::string cmTlsCa;
    std::string cmTlsServerName;
    bool cmPmData{true};
    double progressEvery{10.0};
};

/// Parâmetro RAN de uma RIC Control (IDs do nori-cmf.cc).
struct ControlDecision
{
    uint16_t cellId{0};
    int parameter{0}; //!< 1 CIO, 2 histerese, 3 TTT
    double value{0.0};
};

/// Uma célula: dispositivo, contadores do período, janelas do MRO e estado E2.
struct Cell
{
    uint16_t id{0};       //!< posição na grade (1..19): nó E2, CM e CSVs
    uint16_t nrCellId{0}; //!< cellId do 5G-LENA (RRC, handover, traces)
    Ptr<NrGnbNetDevice> dev;
    Vector pos;
    uint64_t usedRe{0};  //!< REs de dados usados no período
    uint64_t availRe{0}; //!< REs disponíveis no período
    uint32_t prbUsed{0}; //!< ocupação do último período, 0..PRB_SCALE
    std::deque<double> hoWindow;
    std::deque<double> ppWindow;
    std::deque<double> rlfWindow;
    uint64_t hoTotal{0};
    uint64_t ppTotal{0};
    uint64_t rlfTotal{0};
    Ptr<E2Termination> e2Term;
    bool e2Subscribed{false};
    std::map<uint8_t, E2Termination::RicSubscriptionRequest_rval_s> e2Subs;
};

/// Um UE: dispositivo, tráfego do período e histórico de handover.
struct Ue
{
    uint32_t id{0};
    Ptr<Node> node;
    Ptr<NrUeNetDevice> dev;
    uint64_t txBytes{0}; //!< oferecidos pela aplicação no período
    uint64_t rxBytes{0}; //!< recebidos no período
    double sinrDb{std::numeric_limits<double>::quiet_NaN()};
    int32_t previousCell{-1};
    double lastHoTime{-1e9};
    double satisfaction{0.0};
    bool active{false};
    int32_t cellIdx{-1}; //!< servidora no último período (-1: sem conexão)
};

class CmfLenaSimulation
{
  public:
    explicit CmfLenaSimulation(const LenaConfig& cfg)
        : m_cfg(cfg)
    {
    }

    void Setup();
    void Run();

  private:
    void BuildNetwork();
    void ConnectTraces();
    void OpenFiles();
    void SetupE2Terminations();

    void OnSlot(const SfnSf&,
                uint32_t,
                uint32_t usedReg,
                uint32_t,
                uint32_t availRb,
                uint32_t availSym,
                uint16_t,
                uint16_t cellId);
    void OnHandoverStart(uint64_t imsi, uint16_t cellId, uint16_t rnti, uint16_t target);
    void OnHandoverEndOk(uint64_t imsi, uint16_t cellId, uint16_t rnti);
    void OnHandoverEndError(uint64_t imsi, uint16_t cellId, uint16_t rnti);
    void OnRlf(uint64_t imsi, uint16_t cellId, uint16_t rnti);

    void CollectKpis();
    void Progress();
    void ReportToCm();
    void AddCmEvent(const std::string& json);
    void FlushCmEvents();
    void WriteSummary();

    void KpmSubscriptionCallback(uint32_t idx, E2AP_PDU_t* pdu);
    void AddKpmSubscription(uint32_t idx, E2Termination::RicSubscriptionRequest_rval_s params);
    void SendKpmIndication(uint32_t idx);
    void RicControlCallback(uint32_t idx, E2AP_PDU_t* pdu);
    void ApplyDecision(ControlDecision d);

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

    /// Célula pelo cellId do 5G-LENA.
    Cell* CellById(uint16_t nrCellId)
    {
        auto it = m_cellByNr.find(nrCellId);
        return it == m_cellByNr.end() ? nullptr : &m_cells[it->second];
    }

    Ue* UeByImsi(uint64_t imsi)
    {
        auto it = m_ueByImsi.find(imsi);
        return it == m_ueByImsi.end() ? nullptr : &m_ues[it->second];
    }

    Vector Position(const Ue& ue) const
    {
        return ue.node->GetObject<MobilityModel>()->GetPosition();
    }

    LenaConfig m_cfg;
    std::vector<Cell> m_cells;
    std::map<uint16_t, size_t> m_cellByNr; //!< cellId do 5G-LENA -> índice
    std::vector<Ue> m_ues;
    std::map<uint64_t, size_t> m_ueByImsi;
    NodeContainer m_gnbNodes;
    NodeContainer m_ueNodes;
    Ptr<NrHelper> m_nr;
    Ptr<NrPointToPointEpcHelper> m_epc;
    std::vector<Ptr<NoriA3CioHandoverAlgorithm>> m_hoAlgos;

    CmReporter m_cm;
    std::string m_cmEvents;
    uint64_t m_pmEventId{0};

    std::ofstream m_hoFile;
    std::ofstream m_ppFile;
    std::ofstream m_rlfFile;
    std::ofstream m_kpiFile;

    uint64_t m_hoStart{0};
    uint64_t m_hoOk{0};
    uint64_t m_hoError{0};
    uint64_t m_pingPongs{0};
    uint64_t m_rlfs{0};
    double m_satisAcc{0.0};
    uint64_t m_satisSamples{0};
    double m_utilAcc{0.0};
    uint64_t m_utilSamples{0};
    std::chrono::steady_clock::time_point m_wallStart;
};

// ---------------------------------------------------------------------------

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
    // nori-cmf.cc.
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

    CcBwpCreator ccBwpCreator;
    CcBwpCreator::SimpleOperationBandConf bandConf(m_cfg.frequency, m_cfg.bandwidth, 1);
    bandConf.m_numBwp = 1;
    OperationBandInfo band = ccBwpCreator.CreateOperationBandContiguousCc(bandConf);
    Ptr<NrChannelHelper> channel = CreateObject<NrChannelHelper>();
    channel->ConfigureFactories(m_cfg.scenario, "Default", m_cfg.channelModel);
    channel->SetPathlossAttribute("ShadowingEnabled", BooleanValue(m_cfg.shadowing));
    channel->AssignChannelsToBands({band});
    BandwidthPartInfoPtrVector bwps = CcBwpCreator::GetAllBwps({band});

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

    m_nr->AttachToClosestGnb(ueDevs, gnbDevs);
    m_nr->AddX2Interface(m_gnbNodes);

    if (m_cfg.traffic)
    {
        // Perfis do nori-cmf.cc: 96 kb/s (60 %), 5 Mb/s (30 %), 24 Mb/s (10 %);
        // sessões de ~60 s separadas por ~20 s (a primeira começa depois de
        // uma pausa, como as tentativas de conexão do nori-cmf).
        const uint16_t port = 9000;
        for (uint32_t i = 0; i < m_cfg.nUe; ++i)
        {
            PacketSinkHelper sink("ns3::UdpSocketFactory",
                                  InetSocketAddress(Ipv4Address::GetAny(), port));
            ApplicationContainer s = sink.Install(m_ueNodes.Get(i));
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
    for (Cell& c : m_cells)
    {
        c.dev->GetPhy(0)->TraceConnectWithoutContext(
            "SlotDataStats",
            MakeCallback(&CmfLenaSimulation::OnSlot, this));
    }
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

void
CmfLenaSimulation::CollectKpis()
{
    const double now = Now();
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
// Relatórios ao Conflict Manager (mesmo formato do nori-cmf.cc)
// ---------------------------------------------------------------------------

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
// E2 (mesmos nós, funções e medidas do nori-cmf.cc)
// ---------------------------------------------------------------------------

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

    KpmIndicationHeader::KpmRicIndicationHeaderValues headerValues;
    headerValues.m_plmId = PLMN_ID;
    headerValues.m_gnbId = std::to_string(c.id);
    headerValues.m_nrCellId = c.id;
    headerValues.m_timestamp = static_cast<uint64_t>(Simulator::Now().GetMilliSeconds());
    auto header =
        Create<KpmIndicationHeader>(KpmIndicationHeader::GlobalE2nodeType::gNB, headerValues);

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

void
CmfLenaSimulation::WriteSummary()
{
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
