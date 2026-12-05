package main

import (
	"bufio"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"encoding/json"
	"encoding/pem"
	"math"
	"math/big"
	"net"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestParseSDLKeyAndCell(t *testing.T) {
	ns, field, ok := ParseSDLKey("{kpimon},load:12")
	if !ok || ns != "kpimon" || field != "load:12" {
		t.Fatalf("unexpected ParseSDLKey result: ok=%v ns=%q field=%q", ok, ns, field)
	}
	cell, ok := ExtractCellFromField(field)
	if !ok || cell != "12" {
		t.Fatalf("unexpected cell: ok=%v cell=%q", ok, cell)
	}
	if _, _, ok := ParseSDLKey("plainkey"); ok {
		t.Fatal("expected plainkey to fail ParseSDLKey")
	}
	if _, ok := ExtractCellFromField("other:12"); ok {
		t.Fatal("expected non-load field to fail ExtractCellFromField")
	}
}

func TestDecodeFloatValue(t *testing.T) {
	if v, ok := DecodeFloatValue([]byte("-0.4")); !ok || math.Abs(v-(-0.4)) > 1e-9 {
		t.Fatalf("string decode failed: v=%v ok=%v", v, ok)
	}

	var f64 [9]byte
	f64[0] = 0xcb
	binary.BigEndian.PutUint64(f64[1:], math.Float64bits(0.85))
	if v, ok := DecodeFloatValue(f64[:]); !ok || math.Abs(v-0.85) > 1e-9 {
		t.Fatalf("msgpack float64 decode failed: v=%v ok=%v", v, ok)
	}

	fixstr := append([]byte{0xa4}, []byte("0.35")...)
	if v, ok := DecodeFloatValue(fixstr); !ok || math.Abs(v-0.35) > 1e-9 {
		t.Fatalf("msgpack fixstr decode failed: v=%v ok=%v", v, ok)
	}

	if _, ok := DecodeFloatValue([]byte("NaN")); ok {
		t.Fatal("NaN must be rejected")
	}
}

func writeTestCerts(t *testing.T, dir, observerURI string) (caFile, srvCert, srvKey, cliCert, cliKey string) {
	t.Helper()
	caPriv, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	caTmpl := &x509.Certificate{
		SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "test-ca"},
		NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
		KeyUsage: x509.KeyUsageCertSign | x509.KeyUsageCRLSign, IsCA: true, BasicConstraintsValid: true,
	}
	caDER, err := x509.CreateCertificate(rand.Reader, caTmpl, caTmpl, &caPriv.PublicKey, caPriv)
	if err != nil {
		t.Fatal(err)
	}
	caCert, _ := x509.ParseCertificate(caDER)

	writePEM := func(name, typ string, der []byte) string {
		p := filepath.Join(dir, name)
		if err := os.WriteFile(p, pem.EncodeToMemory(&pem.Block{Type: typ, Bytes: der}), 0o600); err != nil {
			t.Fatal(err)
		}
		return p
	}
	caFile = writePEM("ca.pem", "CERTIFICATE", caDER)

	issue := func(prefix string, serial int64, ips []net.IP, uriStr string, eku x509.ExtKeyUsage) (string, string) {
		k, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		if err != nil {
			t.Fatal(err)
		}
		tmpl := &x509.Certificate{
			SerialNumber: big.NewInt(serial), Subject: pkix.Name{CommonName: prefix},
			NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
			KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{eku},
			IPAddresses: ips,
		}
		if uriStr != "" {
			u, _ := url.Parse(uriStr)
			tmpl.URIs = []*url.URL{u}
		}
		der, err := x509.CreateCertificate(rand.Reader, tmpl, caCert, &k.PublicKey, caPriv)
		if err != nil {
			t.Fatal(err)
		}
		kDER, _ := x509.MarshalECPrivateKey(k)
		return writePEM(prefix+".pem", "CERTIFICATE", der), writePEM(prefix+".key", "EC PRIVATE KEY", kDER)
	}

	srvCert, srvKey = issue("server", 2, []net.IP{net.ParseIP("127.0.0.1")}, "", x509.ExtKeyUsageServerAuth)
	cliCert, cliKey = issue("client", 3, nil, observerURI, x509.ExtKeyUsageClientAuth)
	return
}

func TestProxyEndToEndWithMTLS(t *testing.T) {
	const observerURI = "spiffe://ric.example/observer"
	caFile, srvCert, srvKey, cliCert, cliKey := writeTestCerts(t, t.TempDir(), observerURI)

	var mu sync.Mutex
	var got []IntentObservation

	caPEM, _ := os.ReadFile(caFile)
	caPool := x509.NewCertPool()
	caPool.AppendCertsFromPEM(caPEM)
	srvPair, _ := tls.LoadX509KeyPair(srvCert, srvKey)

	cmfSrv := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/ric/v1/cmf/intent/evidence" {
			http.Error(w, "not found", http.StatusNotFound)
			return
		}
		if r.TLS == nil || len(r.TLS.VerifiedChains) == 0 || len(r.TLS.VerifiedChains[0][0].URIs) != 1 ||
			r.TLS.VerifiedChains[0][0].URIs[0].String() != observerURI {
			http.Error(w, "forbidden", http.StatusForbidden)
			return
		}
		var obs IntentObservation
		if err := json.NewDecoder(r.Body).Decode(&obs); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		mu.Lock()
		got = append(got, obs)
		mu.Unlock()
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`{"conflicts":[]}`))
	}))
	cmfSrv.TLS = &tls.Config{
		MinVersion: tls.VersionTLS13, Certificates: []tls.Certificate{srvPair},
		ClientAuth: tls.RequireAndVerifyClientCert, ClientCAs: caPool,
	}
	cmfSrv.StartTLS()
	defer cmfSrv.Close()

	// Mock upstream Redis answering +OK and $-1
	upstreamLn, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer upstreamLn.Close()
	go func() {
		for {
			c, err := upstreamLn.Accept()
			if err != nil {
				return
			}
			go func(conn net.Conn) {
				defer conn.Close()
				r := bufio.NewReader(conn)
				for {
					_, args, err := ReadRESPCommand(r)
					if err != nil {
						return
					}
					if strings.EqualFold(string(args[0]), "SET") {
						_, _ = conn.Write([]byte("+OK\r\n"))
					} else {
						_, _ = conn.Write([]byte("$-1\r\n"))
					}
				}
			}(c)
		}
	}()

	client, err := NewEvidenceClient(EvidenceClientConfig{
		Endpoint: cmfSrv.URL + "/ric/v1/cmf/intent/evidence",
		CertFile: cliCert, KeyFile: cliKey, CAFile: caFile,
	})
	if err != nil {
		t.Fatal(err)
	}

	proxyLn, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	proxy := NewSDLProxy(ProxyConfig{
		UpstreamAddr:      upstreamLn.Addr().String(),
		WatchedNamespaces: map[string]bool{"kpimon": true},
		Resolver:          NewActorResolver("127.0.0.1=Attacker", "unknown"),
		Client:            client,
	})
	go proxy.RunWorker(ctx)
	go func() { _ = proxy.Serve(ctx, proxyLn) }()

	conn, err := net.Dial("tcp", proxyLn.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()

	_, _ = conn.Write([]byte("*3\r\n$3\r\nSET\r\n$15\r\n{kpimon},load:7\r\n$4\r\n-0.4\r\n"))
	_, _ = conn.Write([]byte("*2\r\n$3\r\nGET\r\n$15\r\n{kpimon},load:7\r\n"))

	r := bufio.NewReader(conn)
	if line, _ := r.ReadString('\n'); line != "+OK\r\n" {
		t.Fatalf("expected +OK, got %q", line)
	}
	if line, _ := r.ReadString('\n'); line != "$-1\r\n" {
		t.Fatalf("expected $-1, got %q", line)
	}

	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		mu.Lock()
		n := len(got)
		mu.Unlock()
		if n >= 2 {
			break
		}
		time.Sleep(20 * time.Millisecond)
	}

	mu.Lock()
	defer mu.Unlock()
	if len(got) != 2 {
		t.Fatalf("expected 2 observations, got %d (%+v)", len(got), got)
	}
	if got[0].Kind != "sdl_write" || got[0].Actor != "Attacker" || got[0].Cell != "7" || got[0].Value == nil || *got[0].Value != -0.4 {
		t.Fatalf("unexpected write observation: %+v", got[0])
	}
	if got[1].Kind != "sdl_read" || got[1].Actor != "Attacker" || got[1].Cell != "7" || got[1].Value != nil {
		t.Fatalf("unexpected read observation: %+v", got[1])
	}
}
