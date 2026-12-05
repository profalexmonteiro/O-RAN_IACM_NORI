package main

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// ActorResolver maps client source IPs to O-RAN xApp actor names.
type ActorResolver struct {
	mu           sync.RWMutex
	byIP         map[string]string
	defaultActor string
}

// NewActorResolver parses an actor mapping from either JSON ({"10.0.0.2":"ML"})
// or comma-separated pairs ("10.0.0.2=ML,10.0.0.3=Attacker").
func NewActorResolver(spec, defaultActor string) *ActorResolver {
	m := make(map[string]string)
	trimmed := strings.TrimSpace(spec)
	if strings.HasPrefix(trimmed, "{") {
		_ = json.Unmarshal([]byte(trimmed), &m)
	} else if trimmed != "" {
		for _, item := range strings.Split(trimmed, ",") {
			kv := strings.SplitN(strings.TrimSpace(item), "=", 2)
			if len(kv) == 2 && strings.TrimSpace(kv[0]) != "" && strings.TrimSpace(kv[1]) != "" {
				m[strings.TrimSpace(kv[0])] = strings.TrimSpace(kv[1])
			}
		}
	}
	return &ActorResolver{byIP: m, defaultActor: defaultActor}
}

// Resolve returns the actor name for a remote network address.
func (r *ActorResolver) Resolve(addr net.Addr) string {
	host := ""
	if tcp, ok := addr.(*net.TCPAddr); ok {
		host = tcp.IP.String()
	} else if addr != nil {
		h, _, err := net.SplitHostPort(addr.String())
		if err == nil {
			host = h
		} else {
			host = addr.String()
		}
	}

	r.mu.RLock()
	actor, ok := r.byIP[host]
	r.mu.RUnlock()
	if ok && actor != "" {
		return actor
	}
	if r.defaultActor != "" {
		return r.defaultActor
	}
	if host != "" {
		return host
	}
	return "unknown"
}

// ProxyConfig configures the transparent Redis/SDL observer proxy.
type ProxyConfig struct {
	UpstreamAddr      string
	WatchedNamespaces map[string]bool
	Resolver          *ActorResolver
	Client            *EvidenceClient
	QueueSize         int
	Logger            *log.Logger
}

// SDLProxy intercepts RESP2 commands between xApps and dbaas Redis without
// blocking the data path, forwarding matching observations asynchronously.
type SDLProxy struct {
	cfg     ProxyConfig
	events  chan IntentObservation
	dropped atomic.Int64
	sent    atomic.Int64
	errors  atomic.Int64
}

// NewSDLProxy creates an SDLProxy with a bounded async event queue.
func NewSDLProxy(cfg ProxyConfig) *SDLProxy {
	qSize := cfg.QueueSize
	if qSize <= 0 {
		qSize = 1024
	}
	if cfg.Logger == nil {
		cfg.Logger = log.Default()
	}
	if cfg.Resolver == nil {
		cfg.Resolver = NewActorResolver("", "unknown")
	}
	return &SDLProxy{
		cfg:    cfg,
		events: make(chan IntentObservation, qSize),
	}
}

// RunWorker drains the observation queue and posts events to the CMF until ctx is cancelled.
func (p *SDLProxy) RunWorker(ctx context.Context) {
	for {
		select {
		case <-ctx.Done():
			return
		case obs := <-p.events:
			sendCtx, cancel := context.WithTimeout(ctx, 2*time.Second)
			err := p.cfg.Client.Send(sendCtx, obs)
			cancel()
			if err != nil {
				p.errors.Add(1)
				p.cfg.Logger.Printf("evidence send error (%s actor=%s cell=%s): %v", obs.Kind, obs.Actor, obs.Cell, err)
			} else {
				p.sent.Add(1)
			}
		}
	}
}

// Serve accepts client connections on ln until ctx is cancelled or ln is closed.
func (p *SDLProxy) Serve(ctx context.Context, ln net.Listener) error {
	var wg sync.WaitGroup
	defer wg.Wait()

	go func() {
		<-ctx.Done()
		_ = ln.Close()
	}()

	for {
		conn, err := ln.Accept()
		if err != nil {
			if ctx.Err() != nil || errors.Is(err, net.ErrClosed) {
				return nil
			}
			return err
		}
		wg.Add(1)
		go func(c net.Conn) {
			defer wg.Done()
			p.handleConn(ctx, c)
		}(conn)
	}
}

func (p *SDLProxy) handleConn(ctx context.Context, client net.Conn) {
	defer client.Close()

	dialer := net.Dialer{Timeout: 3 * time.Second}
	upstream, err := dialer.DialContext(ctx, "tcp", p.cfg.UpstreamAddr)
	if err != nil {
		p.cfg.Logger.Printf("upstream dial %s failed: %v", p.cfg.UpstreamAddr, err)
		return
	}
	defer upstream.Close()

	actor := p.cfg.Resolver.Resolve(client.RemoteAddr())

	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		_, _ = io.Copy(client, upstream)
		_ = client.Close()
	}()

	reader := bufio.NewReaderSize(client, 16*1024)
	for {
		wire, args, err := ReadRESPCommand(reader)
		if len(wire) > 0 {
			if _, werr := upstream.Write(wire); werr != nil {
				break
			}
		}
		if err != nil {
			break
		}
		for _, ev := range ExtractSDLEvents(args, p.cfg.WatchedNamespaces) {
			obs := IntentObservation{
				Kind:      string(ev.Kind),
				Actor:     actor,
				Cell:      ev.Cell,
				Namespace: ev.Namespace,
				Value:     ev.Value,
			}
			select {
			case p.events <- obs:
			default:
				p.dropped.Add(1)
			}
		}
	}
	_ = upstream.Close()
	wg.Wait()
}
