package main

import (
	"context"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"
)

func envOr(key, fallback string) string {
	if v := strings.TrimSpace(os.Getenv(key)); v != "" {
		return v
	}
	return fallback
}

func parseWatchedNamespaces(spec string) map[string]bool {
	out := make(map[string]bool)
	for _, ns := range strings.Split(spec, ",") {
		ns = strings.TrimSpace(ns)
		if ns != "" {
			out[ns] = true
		}
	}
	return out
}

func main() {
	logger := log.New(os.Stdout, "[sdl-observer] ", log.LstdFlags|log.LUTC)

	listenAddr := envOr("SDL_PROXY_LISTEN", ":6379")
	upstreamAddr := envOr("SDL_UPSTREAM_ADDR", "service-ricplt-dbaas-tcp.ricplt:6379")
	healthAddr := envOr("SDL_HEALTH_LISTEN", ":8081")
	watched := parseWatchedNamespaces(envOr("SDL_WATCH_NAMESPACES", "kpimon"))
	resolver := NewActorResolver(os.Getenv("SDL_ACTOR_MAP"), envOr("SDL_DEFAULT_ACTOR", "unknown"))

	client, err := NewEvidenceClient(EvidenceClientConfig{
		Endpoint: envOr("CMF_EVIDENCE_URL", "https://service-ricplt-conflictmgr-http.ricplt:8443/ric/v1/cmf/intent/evidence"),
		CertFile: os.Getenv("TLS_CERT_FILE"),
		KeyFile:  os.Getenv("TLS_KEY_FILE"),
		CAFile:   os.Getenv("TLS_CA_FILE"),
		Timeout:  2 * time.Second,
	})
	if err != nil {
		logger.Fatalf("failed to create evidence client: %v", err)
	}

	ln, err := net.Listen("tcp", listenAddr)
	if err != nil {
		logger.Fatalf("failed to listen on %s: %v", listenAddr, err)
	}

	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()

	proxy := NewSDLProxy(ProxyConfig{
		UpstreamAddr:      upstreamAddr,
		WatchedNamespaces: watched,
		Resolver:          resolver,
		Client:            client,
		QueueSize:         1024,
		Logger:            logger,
	})

	mux := http.NewServeMux()
	mux.HandleFunc("/healthz", func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte("ok\n"))
	})
	healthSrv := &http.Server{Addr: healthAddr, Handler: mux, ReadHeaderTimeout: 2 * time.Second}
	go func() {
		if err := healthSrv.ListenAndServe(); err != nil && err != http.ErrServerClosed {
			logger.Printf("health server error: %v", err)
		}
	}()

	go proxy.RunWorker(ctx)

	logger.Printf("listening on %s -> upstream %s (namespaces=%v)", listenAddr, upstreamAddr, watched)
	if err := proxy.Serve(ctx, ln); err != nil {
		logger.Fatalf("proxy serve error: %v", err)
	}

	shutdownCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_ = healthSrv.Shutdown(shutdownCtx)
}
