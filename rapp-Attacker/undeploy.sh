#!/usr/bin/env bash
# Remove os rApps do estudo e limpa as politicas que eles criaram.
set -uo pipefail
cd "$(dirname "$0")"
export KUBECONFIG="${KUBECONFIG:-$HOME/.kube/microk8s-nonrtric.config}"
NS="${NS:-nonrtric}"
PMS_HOST="${PMS_HOST:-http://localhost:30094/a1-policy/v2}"

echo ">> apagando as politicas criadas pelos rApps..."
PMS="$PMS_HOST" ./rapp-malicioso.py --limpar 2>/dev/null || true
PMS="$PMS_HOST" ./rapp-benigno.py  --limpar 2>/dev/null || true

echo ">> removendo pods, job e ConfigMap..."
kubectl -n "$NS" delete -f deploy/rapp-malicioso.yaml --ignore-not-found
kubectl -n "$NS" delete -f deploy/rapp-benigno.yaml   --ignore-not-found
kubectl -n "$NS" delete -f deploy/rapp-detector.yaml  --ignore-not-found
kubectl -n "$NS" delete configmap rapp-attacker-code  --ignore-not-found
echo ">> feito."
