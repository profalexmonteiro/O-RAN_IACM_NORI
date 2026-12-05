package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"time"
)

// IntentObservation matches cmf.IntentObservation in ric-plt-conflictmgr-iacm.
type IntentObservation struct {
	Kind      string   `json:"kind"`
	Actor     string   `json:"actor"`
	Cell      string   `json:"cell"`
	Namespace string   `json:"namespace,omitempty"`
	Value     *float64 `json:"value,omitempty"`
}

// EvidenceClientConfig configures the mTLS HTTP client for /ric/v1/cmf/intent/evidence.
type EvidenceClientConfig struct {
	Endpoint string
	CertFile string
	KeyFile  string
	CAFile   string
	Timeout  time.Duration
}

// EvidenceClient posts SDL observations to ric-plt-conflictmgr-iacm.
type EvidenceClient struct {
	endpoint string
	http     *http.Client
}

// NewEvidenceClient builds an EvidenceClient, configuring mTLS when CertFile is set.
func NewEvidenceClient(cfg EvidenceClientConfig) (*EvidenceClient, error) {
	if cfg.Endpoint == "" {
		return nil, fmt.Errorf("evidence endpoint is required")
	}
	timeout := cfg.Timeout
	if timeout <= 0 {
		timeout = 2 * time.Second
	}

	transport := &http.Transport{
		MaxIdleConns:        16,
		IdleConnTimeout:     30 * time.Second,
		TLSHandshakeTimeout: 3 * time.Second,
	}

	if cfg.CertFile != "" || cfg.KeyFile != "" || cfg.CAFile != "" {
		tlsCfg := &tls.Config{MinVersion: tls.VersionTLS13}
		if cfg.CertFile != "" && cfg.KeyFile != "" {
			cert, err := tls.LoadX509KeyPair(cfg.CertFile, cfg.KeyFile)
			if err != nil {
				return nil, fmt.Errorf("load client keypair: %w", err)
			}
			tlsCfg.Certificates = []tls.Certificate{cert}
		}
		if cfg.CAFile != "" {
			pem, err := os.ReadFile(cfg.CAFile)
			if err != nil {
				return nil, fmt.Errorf("load CA file: %w", err)
			}
			pool := x509.NewCertPool()
			if !pool.AppendCertsFromPEM(pem) {
				return nil, fmt.Errorf("invalid CA PEM in %s", cfg.CAFile)
			}
			tlsCfg.RootCAs = pool
		}
		transport.TLSClientConfig = tlsCfg
	}

	return &EvidenceClient{
		endpoint: cfg.Endpoint,
		http:     &http.Client{Timeout: timeout, Transport: transport},
	}, nil
}

// Send submits a single IntentObservation to the CMF evidence endpoint.
func (c *EvidenceClient) Send(ctx context.Context, obs IntentObservation) error {
	body, err := json.Marshal(obs)
	if err != nil {
		return err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, c.endpoint, bytes.NewReader(body))
	if err != nil {
		return err
	}
	req.Header.Set("Content-Type", "application/json")

	resp, err := c.http.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	_, _ = io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))

	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		return fmt.Errorf("CMF evidence endpoint returned HTTP %d", resp.StatusCode)
	}
	return nil
}
