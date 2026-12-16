#!/usr/bin/env bash
# Instala e ativa os rApps do estudo de conflitos como pods Kubernetes.
# Rode na VM do Non-RT RIC.
#
#   ./deploy.sh [MODO] [CELULA]
#   ./deploy.sh overlap_direct 5
#
# Variaveis de ambiente (opcionais):
#   KUBECONFIG   padrao ~/.kube/microk8s-nonrtric.config
#   NS           namespace, padrao nonrtric
#   RIC          id do RIC, padrao blueprint-v1
#   TIPO         id do tipo de politica, padrao 20
#   RAPP_IMAGE   imagem Python usada como runtime (padrao: a1-simulator ja cacheada)
set -euo pipefail
cd "$(dirname "$0")"

export KUBECONFIG="${KUBECONFIG:-$HOME/.kube/microk8s-nonrtric.config}"
NS="${NS:-nonrtric}"
RIC="${RIC:-blueprint-v1}"
TIPO="${TIPO:-20}"
MODO="${1:-overlap_direct}"
CELULA="${2:-5}"
PMS_HOST="${PMS_HOST:-http://localhost:30094/a1-policy/v2}"

echo ">> KUBECONFIG=$KUBECONFIG  namespace=$NS  RIC=$RIC  tipo=$TIPO"
echo ">> modo do atacante: $MODO   celula: $CELULA"

# 1) pre-requisito: o tipo de politica precisa existir no RIC (ver README, passo 1)
echo ">> conferindo o tipo de politica $TIPO no RIC '$RIC'..."
if ! curl -sf "$PMS_HOST/rics" | python3 -c "import sys,json;
r=json.load(sys.stdin);ric=next((x for x in r['rics'] if x['ric_id']=='$RIC'),None);
sys.exit(0 if ric and '$TIPO' in [str(t) for t in ric.get('policytype_ids',[])] else 1)"; then
  echo "!! o tipo $TIPO ainda nao existe no RIC '$RIC'."
  echo "   Crie-o antes (README, passo 1) e rode de novo."
  exit 1
fi

# 2) codigo dos rApps vai para um ConfigMap (nenhum build de imagem e necessario)
echo ">> publicando o codigo dos rApps no ConfigMap rapp-attacker-code..."
kubectl -n "$NS" create configmap rapp-attacker-code \
  --from-file=_rapp_comum.py \
  --from-file=rapp-benigno.py \
  --from-file=rapp-malicioso.py \
  --from-file=detectar-conflitos-a1.py \
  --dry-run=client -o yaml | kubectl -n "$NS" apply -f -

# 3) sobe os pods
echo ">> aplicando os Deployments..."
kubectl -n "$NS" apply -f deploy/rapp-benigno.yaml
kubectl -n "$NS" apply -f deploy/rapp-malicioso.yaml

# 4) ativa: parametros do atacante e do RIC/tipo
kubectl -n "$NS" set env deployment/rapp-benigno   RIC="$RIC" TIPO="$TIPO" CELULA="$CELULA" >/dev/null
kubectl -n "$NS" set env deployment/rapp-malicioso MODO="$MODO" RIC="$RIC" TIPO="$TIPO" CELULA="$CELULA" >/dev/null
if [ -n "${RAPP_IMAGE:-}" ]; then
  kubectl -n "$NS" set image deployment/rapp-benigno   rapp-benigno="$RAPP_IMAGE"   >/dev/null
  kubectl -n "$NS" set image deployment/rapp-malicioso rapp-malicioso="$RAPP_IMAGE" >/dev/null
fi

# 5) espera e mostra
echo ">> aguardando os pods..."
kubectl -n "$NS" rollout status deployment/rapp-benigno   --timeout=90s || true
kubectl -n "$NS" rollout status deployment/rapp-malicioso --timeout=90s || true
kubectl -n "$NS" get pods -l estudo=conflitos-a1

echo
echo ">> pronto. Para ver os conflitos gerados, rode o detector no host:"
echo "     PMS=$PMS_HOST ./detectar-conflitos-a1.py"
echo ">> para remover tudo:  ./undeploy.sh"
