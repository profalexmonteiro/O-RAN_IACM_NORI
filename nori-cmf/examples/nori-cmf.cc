/* -*-  Mode: C++; c-file-style: "gnu"; indent-tabs-mode:nil; -*- */

// SPDX-License-Identifier: GPL-2.0-only

/**
 * @ingroup examples
 * @file nori-cmf.cc
 * @brief Cenário de rede O-RAN com controle de handover MRO/MLB em conflito.
 *
 * Reimplementação em nível de sistema do *cenário* documentado em
 * https://github.com/czezy/O-RAN_CMF_CM2023 (Conflict Mitigation Framework and
 * Conflict Detection in O-RAN nRT-RIC, IEEE ComMag 2023). Aquele repositório
 * traz a descrição do cenário e os arquivos de resultados brutos, mas nenhum
 * código-fonte; por isso o modelo abaixo foi reconstruído a partir da
 * especificação escrita e calibrado contra os CSVs publicados (veja as notas
 * de "Calibração" junto de cada constante).
 *
 * Este arquivo é, de propósito, *apenas* o lado RAN + E2 do experimento do
 * artigo. O Conflict Mitigation Framework (CD Agent / CR Agent / PMon) **não**
 * é implementado aqui: ele vive no Conflict Manager (`ric-plt-conflictmgr`),
 * componente de plataforma da Near-RT RIC, exatamente onde o artigo o coloca.
 * Este exemplo não tem noção alguma de "conflito": é um simulador fiel de RAN
 * + nós E2 que aplica incondicionalmente qualquer RIC Control Request que
 * receber, venha do xApp que vier.
 *
 * Dois xApps normalmente rodam contra este cenário e disputam a fronteira de
 * handover de cada célula:
 *   - MRO (Mobility Robustness Optimization) escreve histerese e
 *     Time-To-Trigger, guiado pelas razões de ping-pong e de falha de enlace
 *     de rádio (RLF);
 *   - MLB (Mobility Load Balancing) escreve o Cell Individual Offset, guiado
 *     pela utilização de PRBs da célula.
 *
 * Como HOMeasurementOffset (CIO), HOHysteresis e HOTimeToTrigger pertencem ao
 * grupo de parâmetros "CellAffectHandoverBoundary", decisões simultâneas dos
 * dois xApps são um conflito *indireto* na taxonomia do CMF — detectá-lo e
 * mitigá-lo é papel do Conflict Manager, não deste arquivo.
 *
 * Cada célula é um nó E2 real: cria-se uma ns3::E2Termination por estação
 * base, que se conecta à Near-RT RIC indicada por --ipE2TermRic e registra os
 * service models KPM (função RAN 200) e RIC Control (função RAN 300). Os KPIs
 * da célula vão para a RIC como indicações KPM, e as RIC Control Requests
 * vindas de xApps reais são decodificadas e aplicadas à célula como chegam.
 * Quando nenhum xApp da RIC controla um dado parâmetro, uma *emulação* MRO/MLB
 * embutida (não é mecanismo de mitigação de conflitos — só um substituto dos
 * xApps reais) mantém o laço de controle rodando para que o cenário seja
 * reprodutível offline (--useE2=0), que é também como os CSVs de resultado são
 * gerados. Como aqui não há CMF, rodar com --useE2=0 sempre se comporta como a
 * linha de base "CM disabled" do artigo.
 *
 * Com --cmUrl (endereço REST do Conflict Manager, ric-plt-conflictmgr) a
 * simulação também informa ao CM o que só a RAN sabe: eventos de handover, RLF
 * e bloqueio de chamada e as amostras por célula de disponibilidade /
 * satisfação dos usuários (/ric/v1/cmf/results/events e /samples, gravados
 * pelo CM no formato CSV do repositório de referência) e os dados de PM por
 * célula (/ric/v1/cmf/pmdata, ImCD1). Para o experimento com os xApps reais
 * use --emulateXapps=0, para que toda mudança de parâmetro passe pelo CM.
 *
 * Uso:
 *   ./ns3 run "nori-cmf -- --ipE2TermRic=10.244.0.108"
 *   ./ns3 run "nori-cmf -- --ipE2TermRic=10.244.0.108 --emulateXapps=0 --cmUrl=http://10.96.0.10:8080"
 *
 * Com o CM do IACM em modo enforce (mTLS obrigatório), use a porta mTLS e o
 * certificado do cliente (ric-plt-conflictmgr-iacm/deploy/pki/gen-pki.sh):
 *   --cmUrl=https://10.96.0.10:8445 --cmTlsCert=ns3.crt --cmTlsKey=ns3.key
 *   --cmTlsCa=ca.crt --cmTlsServerName=service-ricplt-conflictmgr-http.ricplt
 * (exige OpenSSL na compilação: libssl-dev)
 *   ./ns3 run "nori-cmf -- --useE2=0 --simTime=1000"
 */

#include "ns3/core-module.h"
// nori-module.h tem membros Ptr<> de tipos do RRC do NR, então os cabeçalhos
// do módulo NR também precisam estar visíveis aqui.
#include "ns3/nr-module.h"
#include "ns3/nori-module.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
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

NS_LOG_COMPONENT_DEFINE("NoriCmf");

namespace
{

// ===========================================================================
// Constantes do cenário
// ===========================================================================

/// Número de estações base da implantação hexagonal (fileiras de 3-4-5-4-3).
constexpr uint32_t N_BS = 19;
/// PRBs por célula. Calibração: os traces publicados de "availability" por
/// célula assumem exatamente 101 valores distintos em [0, 1], ou seja, uma
/// grade de 100 PRBs.
constexpr uint32_t PRB_PER_CELL = 100;
/// Largura de banda do PRB: 12 subportadoras x 15 kHz.
constexpr double PRB_BANDWIDTH_HZ = 12 * 15e3;
/// Identidade PLMN usada em todo nó E2, como nos outros exemplos do nori.
const std::string PLMN_ID = "111";
/// IDs das funções RAN registradas na RIC.
constexpr long RAN_FUNCTION_KPM = 200;
constexpr long RAN_FUNCTION_RC = 300;

// ===========================================================================
// Configuração
// ===========================================================================

/// Parâmetros RAN disputados pelos dois xApps.
enum class RanParameter
{
    Cio,          //!< HOMeasurementOffset, escrito pelo MLB
    Hysteresis,   //!< HOHysteresis, escrito pelo MRO
    TimeToTrigger //!< HOTimeToTrigger, escrito pelo MRO
};

/// Todos os parâmetros do cenário. Os valores padrão reproduzem o experimento do
/// artigo; quase todos podem ser alterados pela linha de comando (ver main()).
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

// ===========================================================================
// Modelo de rádio (3GPP TR 38.901, macro urbano)
// ===========================================================================

/// TR 38.901 Tabela 7.4.2-1, probabilidade de LOS no UMa para hUT < 13 m.
double
UmaLosProbability(double d2d)
{
    if (d2d <= 18.0)
    {
        return 1.0;
    }
    return 18.0 / d2d + std::exp(-d2d / 63.0) * (1.0 - 18.0 / d2d);
}

/// TR 38.901 Tabela 7.4.1-1, perda de percurso no UMa [dB].
double
UmaPathloss(double d2d, double hBs, double hUt, double fcGhz, bool los)
{
    d2d = std::max(d2d, 10.0); // o modelo só é definido a partir de 10 m
    const double dh = hBs - hUt;
    const double d3d = std::sqrt(d2d * d2d + dh * dh);
    // Altura efetiva do ambiente: 1 m para hUT abaixo de 13 m.
    const double hE = 1.0;
    const double dBp = 4.0 * (hBs - hE) * (hUt - hE) * (fcGhz * 1e9) / 3e8;

    double plLos;
    if (d2d <= dBp)
    {
        plLos = 28.0 + 22.0 * std::log10(d3d) + 20.0 * std::log10(fcGhz);
    }
    else
    {
        plLos = 28.0 + 40.0 * std::log10(d3d) + 20.0 * std::log10(fcGhz) -
                9.0 * std::log10(dBp * dBp + dh * dh);
    }
    if (los)
    {
        return plLos;
    }
    const double plNlos =
        13.54 + 39.08 * std::log10(d3d) + 20.0 * std::log10(fcGhz) - 0.6 * (hUt - 1.5);
    return std::max(plLos, plNlos);
}

/// Converte dB (ou dBm) para escala linear (ou mW).
double
DbToLin(double db)
{
    return std::pow(10.0, db / 10.0);
}

/// Converte escala linear (ou mW) para dB (ou dBm).
double
LinToDb(double lin)
{
    return 10.0 * std::log10(std::max(lin, 1e-30));
}

// ===========================================================================
// Tabelas de decisão dos xApps
// ===========================================================================
//
// As três tabelas abaixo são as publicadas no README de referência. Cada uma
// ganha um degrau extra, usado quando a razão satura em exatamente 100 %: os
// traces publicados por célula contêm CIO de 3,5 dB, histerese de 10 dB e TTT
// de 5,12 s, valores que não aparecem nas tabelas em si.

/// MRO: razão ping-pong/handover -> Time-To-Trigger [s].
double
PingPongRatioToTtt(double ratio)
{
    static const double kTtt[16] = {0.08,
                                    0.08,
                                    0.08,
                                    0.08, // 0 - 26.67 %
                                    0.1,
                                    0.128,
                                    0.16,
                                    0.256,
                                    0.32,
                                    0.48,
                                    0.512,
                                    0.64,
                                    1.024,
                                    1.28,
                                    2.56,
                                    5.12}; // razão == 100 %
    const int idx = std::min(std::max(static_cast<int>(std::floor(ratio * 15.0)), 0), 15);
    return kTtt[idx];
}

/// MRO: razão RLF/handover -> histerese [dB].
double
RlfRatioToHysteresis(double ratio)
{
    // 0 - 15 % corresponde a 1 dB; depois +0,5 dB a cada 5 %.
    const int idx = std::min(std::max(static_cast<int>(std::floor(ratio * 20.0)), 0), 20);
    return 1.0 + 0.5 * std::max(0, idx - 2);
}

/// MLB: carga da célula -> Cell Individual Offset [dB].
double
LoadToCio(double load)
{
    // 0 - 45,45 % corresponde a 0 dB; depois +0,5 dB a cada 9,09 % (1/11).
    const int idx = std::min(std::max(static_cast<int>(std::floor(load * 11.0)), 0), 11);
    return 0.5 * std::max(0, idx - 4);
}

// ===========================================================================
// Decisão de controle
// ===========================================================================

/// Uma decisão de controle de um xApp, isto é, o conteúdo de uma mensagem E2
/// Control. Detectar/mitigar conflitos não é papel deste arquivo (ver o
/// Conflict Manager, ric-plt-conflictmgr); aqui a decisão é aplicada
/// incondicionalmente, venha de quem vier.
struct ControlDecision
{
    uint32_t cellId{0}; //!< célula alvo
    RanParameter parameter{RanParameter::Cio};
    double value{0.0};
};

// ===========================================================================
// Funções auxiliares de geometria
// ===========================================================================

/// Teste de ponto no polígono por ray casting.
bool
InsidePolygon(const std::vector<Vector>& poly, const Vector& p)
{
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++)
    {
        const double xi = poly[i].x;
        const double yi = poly[i].y;
        const double xj = poly[j].x;
        const double yj = poly[j].y;
        if (((yi > p.y) != (yj > p.y)) && (p.x < (xj - xi) * (p.y - yi) / (yj - yi) + xi))
        {
            inside = !inside;
        }
    }
    return inside;
}

/// Índice de justiça de Jain; NaN quando todas as amostras são zero.
double
JainFairness(const std::vector<double>& x)
{
    double sum = 0.0;
    double sumSq = 0.0;
    for (double v : x)
    {
        sum += v;
        sumSq += v * v;
    }
    if (sumSq <= 0.0)
    {
        return std::numeric_limits<double>::quiet_NaN();
    }
    return (sum * sum) / (static_cast<double>(x.size()) * sumSq);
}

// ===========================================================================
// Relatórios ao Conflict Manager
// ===========================================================================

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

// ===========================================================================
// Entidades da simulação
// ===========================================================================

/// Uma célula (estação base): posição, ocupação de PRBs, parâmetros de handover
/// disputados pelos xApps, janelas de eventos do MRO e estado E2.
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

/// Um usuário: mobilidade, perfil de tráfego, conexão atual e estado dos
/// temporizadores de handover (A3/TTT) e de RLF.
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

// ===========================================================================
// O cenário
// ===========================================================================

/// O cenário completo: constrói a rede, executa os laços de mobilidade/rádio,
/// de controle e de KPIs, fala E2 com a RIC e relata ao Conflict Manager.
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

CmfSimulation::CmfSimulation(const CmfConfig& cfg)
    : m_cfg(cfg)
{
    m_uniform = CreateObject<UniformRandomVariable>();

    m_attemptRv = CreateObject<NormalRandomVariable>();
    m_attemptRv->SetAttribute("Mean", DoubleValue(m_cfg.attemptIntervalMean));
    m_attemptRv->SetAttribute("Variance",
                              DoubleValue(m_cfg.attemptIntervalStd * m_cfg.attemptIntervalStd));

    m_durationRv = CreateObject<NormalRandomVariable>();
    m_durationRv->SetAttribute("Mean", DoubleValue(m_cfg.connectionDurationMean));
    m_durationRv->SetAttribute(
        "Variance",
        DoubleValue(m_cfg.connectionDurationStd * m_cfg.connectionDurationStd));
}

// ---------------------------------------------------------------------------
// Construção
// ---------------------------------------------------------------------------

void
CmfSimulation::BuildBaseStations()
{
    // Fileiras de 3-4-5-4-3 células, reproduzindo figures/base_stations.png do
    // repositório de referência: colunas e fileiras ficam a uma ISD umas das
    // outras e fileiras alternadas são deslocadas de meia ISD. NOTA: o README de
    // referência cita 600 m entre estações base, mas a figura publicada e a
    // faixa de coordenadas dos traces publicados mostram 1200 m; aqui segue-se
    // a figura e o valor é exposto como --isd.
    static const int kRowSize[5] = {3, 4, 5, 4, 3};

    m_bs.clear();
    uint32_t nextId = 1;
    for (int r = 0; r < 5; ++r)
    {
        const int count = kRowSize[r];
        const double y = m_cfg.gridCentre.y + (r - 2) * m_cfg.isd;
        // Centraliza a fileira no centro da grade.
        const double x0 = m_cfg.gridCentre.x - (count - 1) * 0.5 * m_cfg.isd;
        for (int c = 0; c < count; ++c)
        {
            BaseStation bs;
            bs.id = nextId++;
            bs.pos = Vector(x0 + c * m_cfg.isd, y, m_cfg.bsHeight);
            bs.cio = m_cfg.defaultCio;
            bs.hysteresis = m_cfg.defaultHysteresis;
            bs.ttt = m_cfg.defaultTtt;
            m_bs.push_back(bs);
        }
    }
    NS_ABORT_MSG_UNLESS(m_bs.size() == N_BS, "The hexagonal grid must hold 19 cells");
}

void
CmfSimulation::BuildBoundary()
{
    // Hexágono que aproxima a borda de cobertura, como nas figuras: vértices em
    // +/- 2,5 ISD no eixo x e +/- 2,5 ISD nas arestas planas de cima/de baixo.
    const double cx = m_cfg.gridCentre.x;
    const double cy = m_cfg.gridCentre.y;
    const double rx = 2.5 * m_cfg.isd;
    const double ry = 2.5 * m_cfg.isd;
    const double flat = m_cfg.isd;

    m_boundary = {Vector(cx + rx, cy, 0.0),
                  Vector(cx + flat, cy + ry, 0.0),
                  Vector(cx - flat, cy + ry, 0.0),
                  Vector(cx - rx, cy, 0.0),
                  Vector(cx - flat, cy - ry, 0.0),
                  Vector(cx + flat, cy - ry, 0.0)};
}

void
CmfSimulation::BuildUsers()
{
    const double minX = m_cfg.gridCentre.x - 2.5 * m_cfg.isd;
    const double maxX = m_cfg.gridCentre.x + 2.5 * m_cfg.isd;
    const double minY = m_cfg.gridCentre.y - 2.5 * m_cfg.isd;
    const double maxY = m_cfg.gridCentre.y + 2.5 * m_cfg.isd;

    m_ue.clear();
    m_ue.reserve(m_cfg.nUe);
    for (uint32_t i = 0; i < m_cfg.nUe; ++i)
    {
        UserEquipment ue;
        ue.id = i;

        // Amostragem por rejeição dentro do polígono de cobertura.
        Vector p;
        do
        {
            p = Vector(m_uniform->GetValue(minX, maxX),
                       m_uniform->GetValue(minY, maxY),
                       m_cfg.ueHeight);
        } while (!InsidePolygon(m_boundary, p));
        ue.pos = p;
        ue.losRefPos = p;

        ue.direction = m_uniform->GetValue(0.0, 2.0 * M_PI);
        ue.speed = (m_uniform->GetValue() < m_cfg.pedestrianShare) ? m_cfg.pedestrianSpeed
                                                                  : m_cfg.vehicleSpeed;

        const double r = m_uniform->GetValue();
        if (r < m_cfg.profileLowProb)
        {
            ue.profile = 0;
            ue.demandBps = m_cfg.profileLowBps;
        }
        else if (r < m_cfg.profileLowProb + m_cfg.profileMediumProb)
        {
            ue.profile = 1;
            ue.demandBps = m_cfg.profileMediumBps;
        }
        else
        {
            ue.profile = 2;
            ue.demandBps = m_cfg.profileHighBps;
        }

        // Espalha a primeira tentativa de conexão por um tempo médio entre
        // chegadas, para que a rede não comece com uma rajada sincronizada.
        ue.nextAttempt = m_uniform->GetValue(0.0, m_cfg.attemptIntervalMean);

        ue.los.assign(N_BS, 0);
        for (uint32_t b = 0; b < N_BS; ++b)
        {
            const double d2d = std::hypot(ue.pos.x - m_bs[b].pos.x, ue.pos.y - m_bs[b].pos.y);
            ue.los[b] = (m_uniform->GetValue() < UmaLosProbability(d2d)) ? 1 : 0;
        }

        m_ue.push_back(ue);
    }

    m_rxPowerDbm.assign(static_cast<size_t>(m_cfg.nUe) * N_BS, -1e9);
    m_sinrDb.assign(static_cast<size_t>(m_cfg.nUe) * N_BS, -1e9);
}

void
CmfSimulation::OpenTraceFiles()
{
    const std::string dir = m_cfg.outputDir;
    if (!dir.empty())
    {
        // Os exemplos do ns-3 rodam a partir da raiz do código; cria o diretório em melhor esforço.
        const std::string cmd = "mkdir -p '" + dir + "'";
        if (std::system(cmd.c_str()) != 0)
        {
            NS_LOG_WARN("Could not create output directory " << dir);
        }
    }
    const std::string prefix = dir.empty() ? "" : dir + "/";

    auto open = [&prefix](std::ofstream& f, const std::string& name, const std::string& header) {
        f.open(prefix + name);
        NS_ABORT_MSG_IF(!f.is_open(), "Cannot open trace file " << prefix + name);
        f << header << "\n";
        f << std::setprecision(17);
    };

    open(m_availFile, "avail.csv", "time,availability");
    open(m_satisFile, "satis.csv", "time,satisfaction");
    open(m_lbFile, "lb.csv", "time,lb ratio");
    open(m_cbFile, "cb.csv", "time,user,x pos,y pos");
    open(m_rlfFile, "rlf.csv", "time,current bs,user,conn_sinr,x pos,y pos");
    open(m_hoFile, "ho.csv", "time,previous bs,current bs,user,conn_sinr,x pos,y pos");
    open(m_ppFile, "pp.csv", "time,current bs,user,conn_sinr,x pos,y pos,ho pp time");

    m_bsFiles.resize(N_BS);
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        open(m_bsFiles[b], "bs-" + std::to_string(m_bs[b].id) + ".csv",
             "time,current bs,availability,cio,hyst,ttt");
    }
}

void
CmfSimulation::SetupE2Terminations()
{
    if (!m_cfg.useE2)
    {
        NS_LOG_INFO("E2 disabled, the built-in MRO/MLB emulation drives the control loop");
        return;
    }

    for (uint32_t b = 0; b < N_BS; ++b)
    {
        BaseStation& bs = m_bs[b];
        bs.e2Term = CreateObject<E2Termination>(
            m_cfg.ricIp,
            m_cfg.ricPort,
            static_cast<uint16_t>(m_cfg.e2LocalPort + bs.id),
            std::to_string(bs.id),
            PLMN_ID);

        Ptr<KpmFunctionDescription> kpmFd = Create<KpmFunctionDescription>();
        bs.e2Term->RegisterKpmCallbackToE2Sm(
            RAN_FUNCTION_KPM,
            kpmFd,
            std::bind(&CmfSimulation::KpmSubscriptionCallback, this, b, std::placeholders::_1));

        Ptr<RicControlFunctionDescription> ricFd = Create<RicControlFunctionDescription>();
        bs.e2Term->RegisterSmCallbackToE2Sm(
            RAN_FUNCTION_RC,
            ricFd,
            std::bind(&CmfSimulation::RicControlCallback, this, b, std::placeholders::_1));

        // Iniciadas aqui, antes de Simulator::Run, espaçadas em tempo de relógio:
        // um evento agendado em tempo simulado não as espaçaria, porque o
        // escalonador de tempo real dispara de uma vez todos os eventos atrasados
        // enquanto se recupera.
        if (b > 0 && m_cfg.e2StartSpacingMs > 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_cfg.e2StartSpacingMs));
        }
        bs.e2Term->Start();
        NS_LOG_INFO("Cell " << bs.id << " will connect to the RIC at " << m_cfg.ricIp << ":"
                            << m_cfg.ricPort);
    }
}

void
CmfSimulation::Setup()
{
    BuildBaseStations();
    BuildBoundary();
    BuildUsers();
    OpenTraceFiles();
    SetupE2Terminations();

    if (!m_cfg.cmUrl.empty())
    {
        std::string error;
        const CmTlsConfig tls{m_cfg.cmTlsCert, m_cfg.cmTlsKey, m_cfg.cmTlsCa, m_cfg.cmTlsServerName};
        NS_ABORT_MSG_IF(!m_cm.Start(m_cfg.cmUrl, tls, error),
                        "Invalid --cmUrl " << m_cfg.cmUrl << ": " << error);
        std::cout << "Reporting events, KPI samples"
                  << (m_cfg.cmPmData ? " and PM data" : "") << " to the Conflict Manager at "
                  << m_cfg.cmUrl << std::endl;
        // Os resultados de referência começam com uma amostra em t = 0 s.
        Simulator::Schedule(Seconds(0), &CmfSimulation::ReportToCm, this);
    }

    Simulator::Schedule(Seconds(m_cfg.stepTime), &CmfSimulation::Step, this);
    Simulator::Schedule(Seconds(m_cfg.kpiPeriod), &CmfSimulation::CollectKpis, this);
    if (m_cfg.emulateXapps)
    {
        Simulator::Schedule(Seconds(m_cfg.controlPeriod), &CmfSimulation::RunXapps, this);
    }
    else
    {
        std::cout << "Built-in MRO/MLB emulation disabled: only RIC Control Requests change "
                     "the cell parameters"
                  << std::endl;
    }
}

// ---------------------------------------------------------------------------
// Rádio
// ---------------------------------------------------------------------------

double
CmfSimulation::RxPowerDbm(const UserEquipment& ue, uint32_t bsIdx) const
{
    const BaseStation& bs = m_bs[bsIdx];
    const double d2d = std::hypot(ue.pos.x - bs.pos.x, ue.pos.y - bs.pos.y);
    const double pl = UmaPathloss(d2d,
                                  m_cfg.bsHeight,
                                  m_cfg.ueHeight,
                                  m_cfg.centreFrequencyHz / 1e9,
                                  ue.los[bsIdx] != 0);
    return m_cfg.bsTxPowerDbm + m_cfg.bsAntennaGainDb - m_cfg.bsCableLossDb +
           m_cfg.ueAntennaGainDb - m_cfg.ueCableLossDb - pl - m_cfg.bodyLossDb -
           m_cfg.slowFadingMarginDb - m_cfg.foliageLossDb - m_cfg.rainMarginDb;
}

double
CmfSimulation::SpectralEfficiency(double sinrDb) const
{
    const uint32_t streams = (sinrDb >= m_cfg.mimoSinrThresholdDb) ? m_cfg.mimoStreams : 1;
    const double perStream = DbToLin(sinrDb) / streams;
    return streams * std::min(std::log2(1.0 + perStream), m_cfg.maxSpectralEfficiency);
}

uint32_t
CmfSimulation::PrbsNeeded(double demandBps, double sinrDb) const
{
    const double se = SpectralEfficiency(sinrDb);
    if (se <= 0.0)
    {
        return PRB_PER_CELL + 1; // não atendível
    }
    const double perPrbBps = PRB_BANDWIDTH_HZ * se;
    const double needed = std::ceil(demandBps / perPrbBps);
    if (needed > PRB_PER_CELL)
    {
        return PRB_PER_CELL + 1;
    }
    return static_cast<uint32_t>(std::max(1.0, needed));
}

void
CmfSimulation::UpdateRadio()
{
    // Tudo abaixo é expresso por PRB: RxPowerDbm() devolve a potência recebida
    // por PRB, então o ruído também tem de ser integrado sobre um PRB.
    const double noiseDbm =
        -174.0 + 10.0 * std::log10(PRB_BANDWIDTH_HZ) + m_cfg.noiseFigureDb;
    const double noiseLin = DbToLin(noiseDbm);

    for (uint32_t u = 0; u < m_ue.size(); ++u)
    {
        UserEquipment& ue = m_ue[u];

        // Sorteia de novo o estado LOS quando o UE sai da área de correlação.
        if (std::hypot(ue.pos.x - ue.losRefPos.x, ue.pos.y - ue.losRefPos.y) >
            m_cfg.losCorrelationDistance)
        {
            for (uint32_t b = 0; b < N_BS; ++b)
            {
                const double d2d = std::hypot(ue.pos.x - m_bs[b].pos.x, ue.pos.y - m_bs[b].pos.y);
                ue.los[b] = (m_uniform->GetValue() < UmaLosProbability(d2d)) ? 1 : 0;
            }
            ue.losRefPos = ue.pos;
        }

        const size_t base = static_cast<size_t>(u) * N_BS;
        double totalLin = 0.0;
        for (uint32_t b = 0; b < N_BS; ++b)
        {
            const double rx = RxPowerDbm(ue, b);
            m_rxPowerDbm[base + b] = rx;
            // A interferência é ponderada pela utilização da célula
            // interferente: uma célula vazia transmite em pouquíssimos PRBs.
            totalLin += DbToLin(rx) * m_bs[b].loadPrevStep;
        }

        for (uint32_t b = 0; b < N_BS; ++b)
        {
            const double sLin = DbToLin(m_rxPowerDbm[base + b]);
            // Retira da interferência a contribuição da própria célula desejada.
            const double iLin = std::max(0.0, totalLin - sLin * m_bs[b].loadPrevStep);
            const double sinrLin =
                sLin / (iLin * DbToLin(m_cfg.interferenceMarginDb) + noiseLin);
            m_sinrDb[base + b] = LinToDb(sinrLin);
        }
    }
}

// ---------------------------------------------------------------------------
// Mobilidade
// ---------------------------------------------------------------------------

void
CmfSimulation::UpdateMobility()
{
    const double dt = m_cfg.stepTime;
    for (UserEquipment& ue : m_ue)
    {
        if (m_uniform->GetValue() < m_cfg.directionChangeProb)
        {
            ue.direction = m_uniform->GetValue(0.0, 2.0 * M_PI);
        }

        Vector next(ue.pos.x + ue.speed * dt * std::cos(ue.direction),
                    ue.pos.y + ue.speed * dt * std::sin(ue.direction),
                    ue.pos.z);

        if (!InsidePolygon(m_boundary, next))
        {
            // Borda atingida: escolhe uma nova direção que leve de volta para dentro.
            bool ok = false;
            for (int attempt = 0; attempt < 16 && !ok; ++attempt)
            {
                ue.direction = m_uniform->GetValue(0.0, 2.0 * M_PI);
                next = Vector(ue.pos.x + ue.speed * dt * std::cos(ue.direction),
                              ue.pos.y + ue.speed * dt * std::sin(ue.direction),
                              ue.pos.z);
                ok = InsidePolygon(m_boundary, next);
            }
            if (!ok)
            {
                continue; // fica parado neste passo
            }
        }
        ue.pos = next;
    }
}

// ---------------------------------------------------------------------------
// Tratamento de conexões
// ---------------------------------------------------------------------------

void
CmfSimulation::ReleaseExpiredConnections()
{
    const double now = Now();
    for (UserEquipment& ue : m_ue)
    {
        if (ue.servingBs >= 0 && now >= ue.connectionEnd)
        {
            // Libera os recursos imediatamente para que as tentativas de
            // conexão tratadas mais adiante neste mesmo passo os enxerguem.
            BaseStation& bs = m_bs[ue.servingBs];
            bs.prbUsed -= std::min(bs.prbUsed, ue.prbAllocated);
            ue.servingBs = -1;
            ue.a3Target = -1;
            ue.lowSinrSince = -1.0;
            ue.prbNeeded = 0;
            ue.prbAllocated = 0;
            ue.nextAttempt = now + std::max(1.0, m_attemptRv->GetValue());
        }
    }
}

void
CmfSimulation::DetectRadioLinkFailures()
{
    const double now = Now();
    for (UserEquipment& ue : m_ue)
    {
        if (ue.servingBs < 0)
        {
            continue;
        }
        const size_t idx = static_cast<size_t>(ue.id) * N_BS + ue.servingBs;
        const double sinr = m_sinrDb[idx];
        const double rsrp = m_rxPowerDbm[idx];
        ue.connSinrDb = sinr;

        const bool bad = (sinr < m_cfg.rlfSinrThresholdDb) || (rsrp < m_cfg.rxSensitivityDbm);
        if (!bad)
        {
            ue.lowSinrSince = -1.0;
            continue;
        }
        if (ue.lowSinrSince < 0.0)
        {
            ue.lowSinrSince = now;
            continue;
        }
        if (now - ue.lowSinrSince < m_cfg.rlfTimer)
        {
            continue;
        }

        // Falha de enlace de rádio (RLF): a conexão cai.
        BaseStation& bs = m_bs[ue.servingBs];
        bs.rlfWindow.push_back(now);
        bs.rlfTotal++;
        m_rlfs++;
        if (now >= m_cfg.warmupTime)
        {
            m_rlfAfterWarmup++;
        }
        m_rlfFile << now << "," << bs.id << "," << ue.id << "," << sinr << "," << ue.pos.x << ","
                  << ue.pos.y << "\n";
        AddCmEvent("{\"type\":\"rlf\",\"time\":" + JsonNum(now) + ",\"user\":" +
                   std::to_string(ue.id) + ",\"currentBs\":" + std::to_string(bs.id) +
                   ",\"connSinr\":" + JsonNum(sinr) + ",\"x\":" + JsonNum(ue.pos.x) +
                   ",\"y\":" + JsonNum(ue.pos.y) + "}");

        bs.prbUsed -= std::min(bs.prbUsed, ue.prbAllocated);
        ue.servingBs = -1;
        ue.a3Target = -1;
        ue.lowSinrSince = -1.0;
        ue.prbNeeded = 0;
        ue.prbAllocated = 0;
        ue.nextAttempt = now + std::max(1.0, m_attemptRv->GetValue());
    }
}

void
CmfSimulation::RecordHandover(UserEquipment& ue, int32_t fromBs, int32_t toBs)
{
    const double now = Now();
    BaseStation& source = m_bs[fromBs];
    BaseStation& target = m_bs[toBs];

    // Handovers e ping-pongs são atribuídos à célula de origem, cuja histerese e
    // cujo TTT governaram a decisão: é isso que o xApp MRO ajusta.
    source.hoWindow.push_back(now);
    source.hoTotal++;
    m_handovers++;
    if (now >= m_cfg.warmupTime)
    {
        m_hoAfterWarmup++;
    }
    m_hoFile << now << "," << source.id << "," << target.id << "," << ue.id << "," << ue.connSinrDb
             << "," << ue.pos.x << "," << ue.pos.y << "\n";
    // O CM deriva destes os handovers ping-pong, com a mesma regra.
    AddCmEvent("{\"type\":\"handover\",\"time\":" + JsonNum(now) + ",\"user\":" +
               std::to_string(ue.id) + ",\"previousBs\":" + std::to_string(source.id) +
               ",\"currentBs\":" + std::to_string(target.id) + ",\"connSinr\":" +
               JsonNum(ue.connSinrDb) + ",\"x\":" + JsonNum(ue.pos.x) + ",\"y\":" +
               JsonNum(ue.pos.y) + "}");

    const bool pingPong =
        (ue.previousBs == toBs) && ((now - ue.lastHoTime) <= m_cfg.pingPongPeriod);
    if (pingPong)
    {
        source.ppWindow.push_back(now);
        source.ppTotal++;
        m_pingPongs++;
        if (now >= m_cfg.warmupTime)
        {
            m_ppAfterWarmup++;
        }
        m_ppFile << now << "," << target.id << "," << ue.id << "," << ue.connSinrDb << ","
                 << ue.pos.x << "," << ue.pos.y << "," << (now - ue.lastHoTime) << "\n";
    }

    // Move os recursos da célula de origem para a de destino.
    source.prbUsed -= std::min(source.prbUsed, ue.prbAllocated);
    target.prbUsed += ue.prbAllocated;

    ue.previousBs = fromBs;
    ue.lastHoTime = now;
    ue.servingBs = toBs;
    ue.a3Target = -1;
    ue.lowSinrSince = -1.0;
}

void
CmfSimulation::EvaluateHandovers()
{
    const double now = Now();
    for (UserEquipment& ue : m_ue)
    {
        if (ue.servingBs < 0)
        {
            continue;
        }
        const size_t base = static_cast<size_t>(ue.id) * N_BS;
        const BaseStation& serving = m_bs[ue.servingBs];
        const double servingQuality = m_rxPowerDbm[base + ue.servingBs] + serving.cio;

        // Condição de entrada do evento A3, avaliada contra a vizinha mais forte.
        int32_t best = -1;
        double bestQuality = -1e9;
        for (uint32_t b = 0; b < N_BS; ++b)
        {
            if (static_cast<int32_t>(b) == ue.servingBs)
            {
                continue;
            }
            const double q = m_rxPowerDbm[base + b] + m_bs[b].cio;
            if (q > bestQuality)
            {
                bestQuality = q;
                best = static_cast<int32_t>(b);
            }
        }
        if (best < 0)
        {
            continue;
        }

        const bool a3 = bestQuality > servingQuality + serving.hysteresis;
        if (!a3)
        {
            ue.a3Target = -1;
            continue;
        }
        if (ue.a3Target != best)
        {
            // Reinicia o Time-To-Trigger para a nova candidata.
            ue.a3Target = best;
            ue.a3Since = now;
            continue;
        }
        if (now - ue.a3Since < serving.ttt)
        {
            continue;
        }

        // A célula de destino precisa ter espaço para a conexão; senão o
        // handover não é executado e o UE fica na célula atual.
        // Os PRBs do UE estão na célula de origem, então o destino precisa ter
        // a demanda inteira livre.
        const uint32_t needed = PrbsNeeded(ue.demandBps, m_sinrDb[base + best]);
        if (needed > m_bs[best].FreePrbs())
        {
            ue.a3Since = now; // tenta de novo após mais um TTT
            continue;
        }

        RecordHandover(ue, ue.servingBs, best);
    }
}

void
CmfSimulation::HandleConnectionAttempts()
{
    const double now = Now();
    for (UserEquipment& ue : m_ue)
    {
        if (ue.servingBs >= 0 || now < ue.nextAttempt)
        {
            continue;
        }

        const size_t base = static_cast<size_t>(ue.id) * N_BS;

        // Ordena as células pela potência recebida e tenta as mais fortes, uma a uma.
        std::vector<std::pair<double, uint32_t>> ranked;
        ranked.reserve(N_BS);
        for (uint32_t b = 0; b < N_BS; ++b)
        {
            ranked.emplace_back(m_rxPowerDbm[base + b] + m_bs[b].cio, b);
        }
        std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& c) {
            return a.first > c.first;
        });

        bool admitted = false;
        const uint32_t candidates = std::min<uint32_t>(m_cfg.admissionCandidates, N_BS);
        for (uint32_t k = 0; k < candidates && !admitted; ++k)
        {
            const uint32_t b = ranked[k].second;
            if (m_rxPowerDbm[base + b] < m_cfg.rxSensitivityDbm)
            {
                continue;
            }
            const double sinr = m_sinrDb[base + b];
            if (sinr < m_cfg.rlfSinrThresholdDb)
            {
                continue;
            }
            const uint32_t needed = PrbsNeeded(ue.demandBps, sinr);
            if (needed > m_bs[b].FreePrbs())
            {
                continue;
            }

            ue.servingBs = static_cast<int32_t>(b);
            ue.previousBs = -1;
            ue.lastHoTime = -1e9;
            ue.connSinrDb = sinr;
            ue.prbNeeded = needed;
            ue.prbAllocated = needed;
            ue.lowSinrSince = -1.0;
            ue.a3Target = -1;
            ue.connectionEnd = now + std::max(1.0, m_durationRv->GetValue());
            m_bs[b].prbUsed += needed;
            admitted = true;
        }

        if (!admitted)
        {
            // Bloqueio de chamada: nenhuma célula pôde aceitar a conexão.
            m_callBlockades++;
            if (now >= m_cfg.warmupTime)
            {
                m_cbAfterWarmup++;
            }
            m_cbFile << now << "," << ue.id << "," << ue.pos.x << "," << ue.pos.y << "\n";
            AddCmEvent("{\"type\":\"callBlockade\",\"time\":" + JsonNum(now) +
                       ",\"user\":" + std::to_string(ue.id) + ",\"x\":" + JsonNum(ue.pos.x) +
                       ",\"y\":" + JsonNum(ue.pos.y) + "}");
            ue.nextAttempt = now + std::max(1.0, m_attemptRv->GetValue());
        }
    }
}

void
CmfSimulation::AllocateResources()
{
    // Recalcula a demanda de PRBs de cada UE conectado com a SINR atual e
    // reparte proporcionalmente os 100 PRBs de cada célula quando ela está
    // sobrecarregada.
    std::vector<std::vector<uint32_t>> perCell(N_BS);
    for (UserEquipment& ue : m_ue)
    {
        if (ue.servingBs < 0)
        {
            continue;
        }
        const size_t idx = static_cast<size_t>(ue.id) * N_BS + ue.servingBs;
        ue.connSinrDb = m_sinrDb[idx];
        ue.prbNeeded = PrbsNeeded(ue.demandBps, ue.connSinrDb);
        perCell[ue.servingBs].push_back(ue.id);
    }

    for (uint32_t b = 0; b < N_BS; ++b)
    {
        uint32_t demand = 0;
        for (uint32_t ueId : perCell[b])
        {
            demand += m_ue[ueId].prbNeeded;
        }

        if (demand <= PRB_PER_CELL)
        {
            for (uint32_t ueId : perCell[b])
            {
                UserEquipment& ue = m_ue[ueId];
                ue.prbAllocated = ue.prbNeeded;
                ue.satisfaction = 1.0;
            }
            m_bs[b].prbUsed = demand;
        }
        else
        {
            // Redução proporcional justa; a célula termina totalmente carregada.
            const double scale = static_cast<double>(PRB_PER_CELL) / demand;
            uint32_t used = 0;
            for (uint32_t ueId : perCell[b])
            {
                UserEquipment& ue = m_ue[ueId];
                const uint32_t alloc =
                    std::max(1u, static_cast<uint32_t>(std::floor(ue.prbNeeded * scale)));
                ue.prbAllocated = alloc;
                ue.satisfaction =
                    std::min(1.0, static_cast<double>(alloc) / std::max(1u, ue.prbNeeded));
                used += alloc;
            }
            m_bs[b].prbUsed = std::min<uint32_t>(used, PRB_PER_CELL);
        }
    }
}

void
CmfSimulation::Step()
{
    UpdateMobility();
    UpdateRadio();
    ReleaseExpiredConnections();
    DetectRadioLinkFailures();
    EvaluateHandovers();
    HandleConnectionAttempts();
    AllocateResources();

    for (BaseStation& bs : m_bs)
    {
        bs.loadPrevStep = bs.Load();
    }

    if (Now() + m_cfg.stepTime <= m_cfg.simTime + 1e-9)
    {
        Simulator::Schedule(Seconds(m_cfg.stepTime), &CmfSimulation::Step, this);
    }
}

// ---------------------------------------------------------------------------
// Emulação dos xApps (substitui os xApps MRO/MLB reais nas execuções offline)
// ---------------------------------------------------------------------------

void
CmfSimulation::RunXapps()
{
    const double now = Now();

    // Sem detecção/mitigação de conflitos aqui: toda decisão abaixo é aplicada
    // incondicionalmente, exatamente como uma RIC Control Request real vinda de
    // um xApp real é em RicControlCallback()/ApplyRicDecision(). Detectar e
    // mitigar decisões conflitantes é papel do Conflict Manager, antes deste
    // simulador; veja contrib/nori/docs/nori-cmf.md.
    for (BaseStation& bs : m_bs)
    {
        PruneWindow(bs.hoWindow, now);
        PruneWindow(bs.ppWindow, now);
        PruneWindow(bs.rlfWindow, now);

        const double hoCount = static_cast<double>(bs.hoWindow.size());
        const double ppRatio = (hoCount > 0.0) ? bs.ppWindow.size() / hoCount : 0.0;
        const double rlfRatio = (hoCount > 0.0) ? bs.rlfWindow.size() / hoCount : 0.0;

        // xApp MRO: histerese a partir da razão de RLF, TTT a partir da razão de ping-pong.
        if (bs.ricOwned.count(RanParameter::Hysteresis) == 0)
        {
            const double h = RlfRatioToHysteresis(std::min(1.0, rlfRatio));
            if (std::abs(h - bs.hysteresis) > 1e-9)
            {
                ApplyDecision({bs.id, RanParameter::Hysteresis, h});
            }
        }
        if (bs.ricOwned.count(RanParameter::TimeToTrigger) == 0)
        {
            const double t = PingPongRatioToTtt(std::min(1.0, ppRatio));
            if (std::abs(t - bs.ttt) > 1e-9)
            {
                ApplyDecision({bs.id, RanParameter::TimeToTrigger, t});
            }
        }

        // xApp MLB: CIO a partir da carga atual.
        if (bs.ricOwned.count(RanParameter::Cio) == 0)
        {
            const double c = LoadToCio(bs.Load());
            if (std::abs(c - bs.cio) > 1e-9)
            {
                ApplyDecision({bs.id, RanParameter::Cio, c});
            }
        }
    }

    if (now + m_cfg.controlPeriod <= m_cfg.simTime + 1e-9)
    {
        Simulator::Schedule(Seconds(m_cfg.controlPeriod), &CmfSimulation::RunXapps, this);
    }
}

void
CmfSimulation::ApplyDecision(const ControlDecision& d)
{
    BaseStation* bs = nullptr;
    for (BaseStation& candidate : m_bs)
    {
        if (candidate.id == d.cellId)
        {
            bs = &candidate;
            break;
        }
    }
    if (bs == nullptr)
    {
        NS_LOG_WARN("Control decision for unknown cell " << d.cellId);
        return;
    }

    switch (d.parameter)
    {
    case RanParameter::Cio:
        bs->cio = d.value;
        break;
    case RanParameter::Hysteresis:
        bs->hysteresis = d.value;
        break;
    case RanParameter::TimeToTrigger:
        bs->ttt = d.value;
        break;
    }
}

// ---------------------------------------------------------------------------
// KPIs
// ---------------------------------------------------------------------------

void
CmfSimulation::CollectKpis()
{
    const double now = Now();

    std::vector<double> loads;
    loads.reserve(N_BS);
    double availSum = 0.0;
    for (const BaseStation& bs : m_bs)
    {
        loads.push_back(bs.Load());
        availSum += bs.Availability();
    }
    const double meanAvail = availSum / N_BS;

    double satisSum = 0.0;
    uint32_t active = 0;
    for (const UserEquipment& ue : m_ue)
    {
        if (ue.servingBs >= 0)
        {
            satisSum += ue.satisfaction;
            active++;
        }
    }
    const double meanSatis =
        active > 0 ? satisSum / active : std::numeric_limits<double>::quiet_NaN();
    const double lbRatio = JainFairness(loads);

    auto writeValue = [](std::ofstream& f, double t, double v) {
        f << t << ",";
        if (std::isnan(v))
        {
            f << "nan\n";
        }
        else
        {
            f << v << "\n";
        }
    };
    writeValue(m_availFile, now, meanAvail);
    writeValue(m_satisFile, now, meanSatis);
    writeValue(m_lbFile, now, lbRatio);

    for (uint32_t b = 0; b < N_BS; ++b)
    {
        const BaseStation& bs = m_bs[b];
        m_bsFiles[b] << now << "," << bs.id << "," << bs.Availability() << "," << bs.cio << ","
                     << bs.hysteresis << "," << bs.ttt << "\n";
    }
    ReportToCm();

    if (now >= m_cfg.warmupTime)
    {
        m_availAcc += meanAvail;
        m_availSamples++;
        if (!std::isnan(meanSatis))
        {
            m_satisAcc += meanSatis;
            m_satisSamples++;
        }
        if (!std::isnan(lbRatio))
        {
            m_lbAcc += lbRatio;
            m_lbSamples++;
        }
    }

    if (now + m_cfg.kpiPeriod <= m_cfg.simTime + 1e-9)
    {
        Simulator::Schedule(Seconds(m_cfg.kpiPeriod), &CmfSimulation::CollectKpis, this);
    }
}

// ---------------------------------------------------------------------------
// Relatórios ao Conflict Manager
// ---------------------------------------------------------------------------

void
CmfSimulation::AddCmEvent(const std::string& json)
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
    // Mantém cada requisição bem abaixo do limite de corpo do CM.
    if (m_cmEvents.size() > (1u << 20))
    {
        FlushCmEvents();
    }
}

void
CmfSimulation::FlushCmEvents()
{
    if (m_cmEvents.empty())
    {
        return;
    }
    m_cm.Post("/ric/v1/cmf/results/events", "[" + m_cmEvents + "]");
    m_cmEvents.clear();
}

void
CmfSimulation::ReportToCm()
{
    if (!m_cm.Enabled())
    {
        return;
    }
    const double now = Now();
    // Primeiro os eventos até agora, depois a amostra deste instante.
    FlushCmEvents();

    std::vector<uint32_t> activeUes(N_BS, 0);
    std::vector<double> satisSum(N_BS, 0.0);
    double totalSatis = 0.0;
    uint32_t totalActive = 0;
    for (const UserEquipment& ue : m_ue)
    {
        if (ue.servingBs >= 0)
        {
            activeUes[ue.servingBs]++;
            satisSum[ue.servingBs] += ue.satisfaction;
            totalSatis += ue.satisfaction;
            totalActive++;
        }
    }

    std::ostringstream sample;
    sample << "{\"time\":" << JsonNum(now) << ",\"cells\":[";
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        sample << (b ? "," : "") << "{\"id\":" << m_bs[b].id
               << ",\"availability\":" << JsonNum(m_bs[b].Availability()) << "}";
    }
    sample << "]";
    if (totalActive > 0)
    {
        // Mesma média de CollectKpis(); omitida (nan) sem usuários conectados.
        sample << ",\"satisfaction\":" << JsonNum(totalSatis / totalActive);
    }
    sample << "}";
    m_cm.Post("/ric/v1/cmf/results/samples", sample.str());

    if (!m_cfg.cmPmData)
    {
        return;
    }
    // Dados de PM por nó E2 (ImCD1), como as indicações KPM os carregam: o PMon
    // do CM procura degradações da satisfação média dos UEs.
    const std::string ts = WallClockRfc3339();
    for (uint32_t b = 0; b < N_BS; ++b)
    {
        if (activeUes[b] == 0)
        {
            continue;
        }
        char eventId[32];
        std::snprintf(eventId, sizeof(eventId), "Perf%08llu",
                      static_cast<unsigned long long>(++m_pmEventId));
        const long permille = std::lround(1000.0 * satisSum[b] / activeUes[b]);
        std::ostringstream pm;
        pm << "{\"source\":{\"name\":\"gNB-" << m_bs[b].id << "\",\"id\":\"" << m_bs[b].id
           << "\"},\"event\":{\"id\":\"" << eventId << "\",\"timestamp\":\"" << ts
           << "\",\"type\":\"perfStream\",\"data\":{\"attributes\":["
           << "{\"name\":\"QoS.MeanUeSatisfactionPermille\",\"value\":\"" << permille << "\"},"
           << "{\"name\":\"RRU.PrbUsedDl\",\"value\":\"" << m_bs[b].prbUsed << "\"}]}}}";
        m_cm.Post("/ric/v1/cmf/pmdata", pm.str());
    }
}

void
CmfSimulation::WriteSummary()
{
    std::ostringstream os;
    os << "\n==================== NORI CMF summary ====================\n"
       << "Simulated time              : " << m_cfg.simTime << " s (warm-up " << m_cfg.warmupTime
       << " s discarded)\n"
       << "Base stations / users       : " << N_BS << " / " << m_cfg.nUe << "\n"
       << "----------------------------------------------------------\n"
       << "Mean BS load                : "
       << (m_availSamples ? 1.0 - m_availAcc / m_availSamples : 0.0) << "\n"
       << "Mean user satisfaction      : "
       << (m_satisSamples ? m_satisAcc / m_satisSamples : 0.0) << "\n"
       << "Mean load-balancing (Jain)  : " << (m_lbSamples ? m_lbAcc / m_lbSamples : 0.0) << "\n"
       << "----------------------------------------------------------\n"
       << "Handovers                   : " << m_hoAfterWarmup << "\n"
       << "Ping-pong handovers         : " << m_ppAfterWarmup << "\n"
       << "Radio link failures         : " << m_rlfAfterWarmup << "\n"
       << "Call blockades              : " << m_cbAfterWarmup << "\n";
    if (!m_cfg.cmUrl.empty())
    {
        os << "----------------------------------------------------------\n"
           << "Requests to the CM sent/lost: " << m_cm.Sent() << " / " << m_cm.Failed() << "\n";
    }
    os << "==========================================================\n";

    std::cout << os.str();
    const std::string prefix = m_cfg.outputDir.empty() ? "" : m_cfg.outputDir + "/";
    std::ofstream summary(prefix + "summary.txt");
    if (summary.is_open())
    {
        summary << os.str();
    }
}

// ---------------------------------------------------------------------------
// Interface E2 com a Near-RT RIC
// ---------------------------------------------------------------------------

void
CmfSimulation::KpmSubscriptionCallback(uint32_t bsIdx, E2AP_PDU_t* pdu)
{
    NS_LOG_INFO("RIC Subscription Request received for cell " << m_bs[bsIdx].id);
    E2Termination::RicSubscriptionRequest_rval_s params =
        m_bs[bsIdx].e2Term->ProcessRicSubscriptionRequest(pdu);
    // O callback roda na thread do e2sim; volta para a thread do simulador.
    Simulator::ScheduleWithContext(1, Seconds(0), &CmfSimulation::AddKpmSubscription, this, bsIdx, params);
}

void
CmfSimulation::AddKpmSubscription(uint32_t bsIdx, E2Termination::RicSubscriptionRequest_rval_s params)
{
    BaseStation& bs = m_bs[bsIdx];
    bs.e2Subs[params.actionId] = params;
    NS_LOG_INFO("Cell " << bs.id << ": KPM subscription for RIC Action ID "
                        << static_cast<int>(params.actionId) << " (" << bs.e2Subs.size()
                        << " subscription(s))");
    // A single periodic chain per cell, started by its first subscription: the
    // indication timing does not depend on how many xApps subscribe.
    if (!bs.e2Subscribed)
    {
        bs.e2Subscribed = true;
        SendKpmIndication(bsIdx);
    }
}

void
CmfSimulation::SendKpmIndication(uint32_t bsIdx)
{
    BaseStation& bs = m_bs[bsIdx];
    if (!bs.e2Subscribed || bs.e2Term == nullptr)
    {
        return;
    }

    const double now = Now();
    PruneWindow(bs.hoWindow, now);
    PruneWindow(bs.ppWindow, now);
    PruneWindow(bs.rlfWindow, now);

    uint32_t activeUes = 0;
    double satisSum = 0.0;
    for (const UserEquipment& ue : m_ue)
    {
        if (ue.servingBs == static_cast<int32_t>(bsIdx))
        {
            activeUes++;
            satisSum += ue.satisfaction;
        }
    }

    // --- Cabeçalho da indicação ---
    KpmIndicationHeader::KpmRicIndicationHeaderValues headerValues;
    headerValues.m_plmId = PLMN_ID;
    headerValues.m_gnbId = std::to_string(bs.id);
    headerValues.m_nrCellId = bs.id;
    headerValues.m_timestamp = static_cast<uint64_t>(Simulator::Now().GetMilliSeconds());
    auto header =
        Create<KpmIndicationHeader>(KpmIndicationHeader::GlobalE2nodeType::gNB, headerValues);

    // --- Contêiner de medidas do O-DU ---
    auto qciReport = Create<EpcDuPmContainer>();
    qciReport->m_qci = 1;
    qciReport->m_dlPrbUsage = static_cast<long>(bs.prbUsed); // 100 PRBs, então já é uma porcentagem
    qciReport->m_ulPrbUsage = 0;

    auto servedPlmn = Create<ServedPlmnPerCell>();
    servedPlmn->m_plmId = PLMN_ID;
    servedPlmn->m_nrCellId = bs.id;
    servedPlmn->m_perQciReportItems.insert(qciReport);

    auto cellReport = Create<CellResourceReport>();
    cellReport->m_plmId = PLMN_ID;
    cellReport->m_nrCellId = bs.id;
    cellReport->dlAvailablePrbs = PRB_PER_CELL;
    cellReport->ulAvailablePrbs = PRB_PER_CELL;
    cellReport->m_servedPlmnPerCellItems.insert(servedPlmn);

    auto duValues = Create<ODuContainerValues>();
    duValues->m_cellResourceReportItems.insert(cellReport);

    // --- Itens de medida da célula consumidos pelos xApps MRO e MLB ---
    auto cellItems = Create<MeasurementItemList>();
    cellItems->AddItem<long>("RRU.PrbUsedDl", static_cast<long>(bs.prbUsed));
    cellItems->AddItem<long>("RRU.PrbAvailDl", static_cast<long>(PRB_PER_CELL));
    cellItems->AddItem<long>("DRB.MeanActiveUeDl", static_cast<long>(activeUes));
    cellItems->AddItem<long>("HO.TotNbrOut", static_cast<long>(bs.hoWindow.size()));
    cellItems->AddItem<long>("HO.PingPongNbrOut", static_cast<long>(bs.ppWindow.size()));
    cellItems->AddItem<long>("RRC.ReEstabAtt.RLF", static_cast<long>(bs.rlfWindow.size()));
    // Valores atuais dos parâmetros disputados, em mili-unidades para que
    // sobrevivam à codificação inteira dos valores de medida do KPM.
    cellItems->AddItem<long>("MLB.CioMilliDb", std::lround(bs.cio * 1000.0));
    cellItems->AddItem<long>("MRO.HysteresisMilliDb", std::lround(bs.hysteresis * 1000.0));
    cellItems->AddItem<long>("MRO.TimeToTriggerMs", std::lround(bs.ttt * 1000.0));
    cellItems->AddItem<long>("QoS.MeanUeSatisfactionPermille",
                             activeUes ? std::lround(1000.0 * satisSum / activeUes) : 0L);

    KpmIndicationMessage::KpmIndicationMessageValues msgValues;
    msgValues.m_cellObjectId = "NRCellDU_" + std::to_string(bs.id);
    msgValues.m_pmContainerValues = duValues;
    msgValues.m_cellMeasurementItems = cellItems;
    auto message = Create<KpmIndicationMessage>(msgValues);

    // The same indication (same header and message, built once) to every
    // subscription of the cell: each xApp receives the same data at the same time.
    for (const auto& [actionId, sp] : bs.e2Subs)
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
        bs.e2Term->SendE2Message(pdu);
        delete pdu;
    }

    if (now + m_cfg.e2Periodicity <= m_cfg.simTime + 1e-9)
    {
        Simulator::ScheduleWithContext(1,
                                       Seconds(m_cfg.e2Periodicity),
                                       &CmfSimulation::SendKpmIndication,
                                       this,
                                       bsIdx);
    }
}

void
CmfSimulation::RicControlCallback(uint32_t bsIdx, E2AP_PDU_t* pdu)
{
    NS_LOG_INFO("RIC Control Request received for cell " << m_bs[bsIdx].id);

    Ptr<RicControlMessage> msg = Create<RicControlMessage>(pdu);

    // A mensagem de controle E2SM-RC traz uma lista plana de parâmetros RAN
    // (E2SM-RC-ControlMessage-Format1 / ranParameters-List). Cada
    // RANParameter-Item é autocontido: ranParameterItem-ID identifica o
    // parâmetro e ranParameter-Value/valueInt traz o valor em mili-unidades
    // (mili-dB para CIO/histerese, milissegundos para TTT). A convenção usada
    // aqui, e esperada dos xApps MRO/MLB, é:
    //   1 = HOMeasurementOffset (CIO), 2 = HOHysteresis, 3 = HOTimeToTrigger
    const std::vector<RANParameterItem>& items = msg->m_valuesExtracted;
    for (const RANParameterItem& item : items)
    {
        if (item.m_valueType != RANParameterItem::ValueType::Int)
        {
            NS_LOG_WARN("Ignoring a non-integer RAN parameter (id " << item.m_id << ")");
            continue;
        }

        ControlDecision d;
        d.cellId = m_bs[bsIdx].id;
        d.value = item.m_valueInt / 1000.0;

        switch (item.m_id)
        {
        case 1:
            d.parameter = RanParameter::Cio;
            break;
        case 2:
            d.parameter = RanParameter::Hysteresis;
            break;
        case 3:
            d.parameter = RanParameter::TimeToTrigger;
            break;
        default:
            NS_LOG_WARN("Unknown RAN parameter id " << item.m_id);
            continue;
        }

        // Aplicada na thread do simulador, como toda outra mudança de estado.
        Simulator::ScheduleWithContext(1,
                                       Seconds(0),
                                       &CmfSimulation::ApplyRicDecision,
                                       this,
                                       d);
    }
}

void
CmfSimulation::ApplyRicDecision(ControlDecision d)
{
    // Um xApp real na RIC agora é dono deste parâmetro: a emulação embutida
    // deixa de escrevê-lo para que os dois laços de controle não briguem.
    // A decisão em si é aplicada incondicionalmente: ela já passou pela
    // detecção/mitigação de conflitos do Conflict Manager antes de ser enviada
    // como RIC Control Request, então não resta nada a arbitrar aqui.
    for (BaseStation& bs : m_bs)
    {
        if (bs.id == d.cellId)
        {
            bs.ricOwned.insert(d.parameter);
            break;
        }
    }
    ApplyDecision(d);
}

// ---------------------------------------------------------------------------

void
CmfSimulation::Run()
{
    Simulator::Stop(Seconds(m_cfg.simTime));
    Simulator::Run();
    // Eventos do último período de KPI; depois espera o CM receber tudo.
    FlushCmEvents();
    m_cm.Stop();
    WriteSummary();
    Simulator::Destroy();
}

} // namespace

/// Lê as opções de linha de comando, zera o aquecimento se ele cobrir a execução
/// inteira, fixa a semente, ativa o tempo real quando o E2 está ligado e executa
/// o cenário.
int
main(int argc, char* argv[])
{
    // The e2sim library logs with printf from one thread per cell. Redirected to a
    // file, stdout is block buffered and the last E2 setup lines stay in the buffer:
    // run_experiment.sh, which counts them in ns3.log, would see fewer than 19 cells.
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::cout << std::unitbuf;

    CmfConfig cfg;

    CommandLine cmd(__FILE__);
    cmd.AddValue("simTime", "Total simulated time in seconds", cfg.simTime);
    cmd.AddValue("stepTime", "UE position and measurement update period in seconds", cfg.stepTime);
    cmd.AddValue("kpiPeriod", "KPI polling period in seconds", cfg.kpiPeriod);
    cmd.AddValue("controlPeriod", "xApp decision period in seconds", cfg.controlPeriod);
    cmd.AddValue("warmupTime", "Initial time discarded from the averages", cfg.warmupTime);
    cmd.AddValue("nUe", "Number of user equipments", cfg.nUe);
    cmd.AddValue("isd", "Inter-site distance in meters", cfg.isd);
    cmd.AddValue("rxSensitivity", "UE receiver sensitivity in dBm", cfg.rxSensitivityDbm);
    cmd.AddValue("rlfSinrThreshold", "SINR below which the link fails, in dB",
                 cfg.rlfSinrThresholdDb);
    cmd.AddValue("pingPongPeriod", "Ping-pong handover detection window in seconds",
                 cfg.pingPongPeriod);
    cmd.AddValue("mroWindow", "Statistics window of the MRO xApp in seconds", cfg.mroWindow);
    cmd.AddValue("outputDir", "Directory receiving the CSV and JSON traces", cfg.outputDir);
    cmd.AddValue("rngSeed", "RNG seed", cfg.rngSeed);
    cmd.AddValue("rngRun", "RNG run number", cfg.rngRun);
    cmd.AddValue("useE2", "Connect every cell to the Near-RT RIC over E2", cfg.useE2);
    cmd.AddValue("ipE2TermRic", "IP address of the RIC E2 termination", cfg.ricIp);
    cmd.AddValue("e2Periodicity", "KPM indication period in seconds", cfg.e2Periodicity);
    cmd.AddValue("e2StartSpacing",
                 "Interval in ms between the E2 connections of consecutive cells (the e2term "
                 "accepts only some of simultaneous SCTP associations)",
                 cfg.e2StartSpacingMs);
    cmd.AddValue("emulateXapps",
                 "Run the built-in MRO/MLB emulation for parameters no real xApp drives "
                 "(disable it in the experiment with the real xApps)",
                 cfg.emulateXapps);
    cmd.AddValue("cmUrl",
                 "REST address of the Conflict Manager (http://host:port, or https://host:port "
                 "with --cmTls*) receiving the RAN events, KPI samples and PM data; empty: no "
                 "reporting",
                 cfg.cmUrl);
    cmd.AddValue("cmTlsCert", "https --cmUrl: client certificate (PEM, SAN urn:uuid:<id>)",
                 cfg.cmTlsCert);
    cmd.AddValue("cmTlsKey", "https --cmUrl: client private key (PEM)", cfg.cmTlsKey);
    cmd.AddValue("cmTlsCa", "https --cmUrl: CA of the Conflict Manager certificate (PEM)",
                 cfg.cmTlsCa);
    cmd.AddValue("cmTlsServerName",
                 "https --cmUrl: name in the Conflict Manager certificate (default: URL host), "
                 "e.g. service-ricplt-conflictmgr-http.ricplt when the URL uses the ClusterIP",
                 cfg.cmTlsServerName);
    cmd.AddValue("cmPmData", "Also send per-cell PM data (ImCD1) to the Conflict Manager",
                 cfg.cmPmData);
    cmd.Parse(argc, argv);

    if (cfg.warmupTime >= cfg.simTime)
    {
        NS_LOG_WARN("warmupTime (" << cfg.warmupTime << " s) covers the whole run, averaging over "
                                   << "the full simulation instead");
        std::cerr << "Warning: warmupTime >= simTime, averaging over the full simulation\n";
        cfg.warmupTime = 0.0;
    }

    RngSeedManager::SetSeed(cfg.rngSeed);
    RngSeedManager::SetRun(cfg.rngRun);

    if (cfg.useE2)
    {
        // A terminação E2 conversa com uma RIC real, então a simulação precisa
        // rodar em tempo de relógio.
        GlobalValue::Bind("SimulatorImplementationType",
                          StringValue("ns3::RealtimeSimulatorImpl"));
        LogComponentEnable("E2Termination", LOG_LEVEL_INFO);
    }

    CmfSimulation sim(cfg);
    sim.Setup();
    sim.Run();

    return EXIT_SUCCESS;
}
