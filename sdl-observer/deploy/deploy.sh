#!/bin/bash
# Builds (optional), provisions mTLS certificates, and deploys sdl-observer
# in namespace ricplt as service-ricplt-sdl-observer:6379.
set -euo pipefail

cd "$(dirname "$0")/.."
NAMESPACE=ricplt
REGISTRY=127.0.0.1:5001
IMAGE=$REGISTRY/sdl-observer:1.0.0
OBSERVER_URI="spiffe://ric.example/observer"
BUILD=1

while [[ $# -gt 0 ]]; do
    case "$1" in
        --observer-uri) OBSERVER_URI="$2"; shift 2 ;;
        --skip-build) BUILD=0; shift ;;
        -h|--help) sed -n '2,4p' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

if [[ $BUILD -eq 1 ]]; then
    docker build . -t "$IMAGE" --network host
    docker push "$IMAGE"
fi

if ! kubectl get secret -n $NAMESPACE iacm-evidence-tls >/dev/null 2>&1 || \
   ! kubectl get secret -n $NAMESPACE sdl-observer-tls >/dev/null 2>&1; then
    TMP=$(mktemp -d)
    trap 'rm -rf "$TMP"' EXIT

    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
        -keyout "$TMP/ca.key" -out "$TMP/ca.crt" -days 365 -subj "/CN=iacm-evidence-ca" 2>/dev/null

    cat > "$TMP/srv.ext" <<EOF
basicConstraints=CA:FALSE
keyUsage=digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=DNS:service-ricplt-conflictmgr-http.ricplt,DNS:service-ricplt-conflictmgr-http
EOF
    openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
        -keyout "$TMP/srv.key" -out "$TMP/srv.csr" -subj "/CN=conflictmgr-evidence" 2>/dev/null
    openssl x509 -req -in "$TMP/srv.csr" -CA "$TMP/ca.crt" -CAkey "$TMP/ca.key" -CAcreateserial \
        -out "$TMP/srv.crt" -days 365 -extfile "$TMP/srv.ext" 2>/dev/null

    cat > "$TMP/cli.ext" <<EOF
basicConstraints=CA:FALSE
keyUsage=digitalSignature
extendedKeyUsage=clientAuth
subjectAltName=URI:$OBSERVER_URI
EOF
    openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
        -keyout "$TMP/cli.key" -out "$TMP/cli.csr" -subj "/CN=sdl-observer" 2>/dev/null
    openssl x509 -req -in "$TMP/cli.csr" -CA "$TMP/ca.crt" -CAkey "$TMP/ca.key" -CAcreateserial \
        -out "$TMP/cli.crt" -days 365 -extfile "$TMP/cli.ext" 2>/dev/null

    # delete + create instead of "create --dry-run=client | apply": the RIC VM runs
    # kubectl 1.16, which only knows the boolean --dry-run. Both secrets are recreated
    # together: they share the CA generated above.
    kubectl delete secret -n $NAMESPACE iacm-evidence-tls sdl-observer-tls --ignore-not-found
    kubectl create secret generic iacm-evidence-tls -n $NAMESPACE \
        --from-file=tls.crt="$TMP/srv.crt" \
        --from-file=tls.key="$TMP/srv.key" \
        --from-file=client-ca.crt="$TMP/ca.crt"

    kubectl create secret generic sdl-observer-tls -n $NAMESPACE \
        --from-file=tls.crt="$TMP/cli.crt" \
        --from-file=tls.key="$TMP/cli.key" \
        --from-file=ca.crt="$TMP/ca.crt"
fi

kubectl apply -f - <<EOF
apiVersion: apps/v1
kind: Deployment
metadata:
  name: deployment-ricplt-sdl-observer
  namespace: $NAMESPACE
  labels:
    app: ricplt-sdl-observer
spec:
  replicas: 1
  selector:
    matchLabels:
      app: ricplt-sdl-observer
  template:
    metadata:
      labels:
        app: ricplt-sdl-observer
    spec:
      containers:
        - name: sdl-observer
          image: $IMAGE
          imagePullPolicy: Always
          env:
            - name: SDL_PROXY_LISTEN
              value: ":6379"
            - name: SDL_UPSTREAM_ADDR
              value: "service-ricplt-dbaas-tcp.ricplt:6379"
            - name: SDL_WATCH_NAMESPACES
              value: "kpimon"
            - name: CMF_EVIDENCE_URL
              value: "https://service-ricplt-conflictmgr-http.ricplt:8444/ric/v1/cmf/intent/evidence"
            - name: TLS_CERT_FILE
              value: "/etc/sdl-observer/tls/tls.crt"
            - name: TLS_KEY_FILE
              value: "/etc/sdl-observer/tls/tls.key"
            - name: TLS_CA_FILE
              value: "/etc/sdl-observer/tls/ca.crt"
          ports:
            - name: redis
              containerPort: 6379
            - name: health
              containerPort: 8081
          volumeMounts:
            - name: tls
              mountPath: /etc/sdl-observer/tls
              readOnly: true
          livenessProbe:
            httpGet:
              path: /healthz
              port: 8081
            initialDelaySeconds: 3
            periodSeconds: 10
          readinessProbe:
            httpGet:
              path: /healthz
              port: 8081
            initialDelaySeconds: 3
            periodSeconds: 10
      volumes:
        - name: tls
          secret:
            secretName: sdl-observer-tls
---
apiVersion: v1
kind: Service
metadata:
  name: service-ricplt-sdl-observer
  namespace: $NAMESPACE
  labels:
    app: ricplt-sdl-observer
spec:
  type: ClusterIP
  ports:
    - name: redis
      port: 6379
      targetPort: redis
  selector:
    app: ricplt-sdl-observer
EOF

kubectl rollout status -n $NAMESPACE deployment/deployment-ricplt-sdl-observer --timeout=120s
