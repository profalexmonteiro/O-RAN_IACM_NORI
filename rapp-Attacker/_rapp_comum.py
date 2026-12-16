"""Funcoes comuns dos rApps de estudo: cliente REST do Policy Management Service.

Um rApp nao toca a RAN: ele age so pela interface A1, criando politicas no PMS
(porta 30094 do Non-RT RIC). Estes scripts usam apenas a biblioteca padrao."""
import json, os, sys, urllib.request, urllib.error

PMS = os.environ.get("PMS", "http://localhost:30094/a1-policy/v2")


def _req(metodo, caminho, corpo=None):
    dados = json.dumps(corpo).encode() if corpo is not None else None
    r = urllib.request.Request(PMS + caminho, data=dados, method=metodo,
                               headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(r, timeout=10) as resp:
            texto = resp.read().decode()
            return resp.status, (json.loads(texto) if texto.strip() else None)
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def exige_pronto(ric, tipo):
    """Confere que o RIC esta AVAILABLE e que o tipo de politica ja foi reconhecido."""
    cod, corpo = _req("GET", "/rics")
    if cod != 200:
        sys.exit(f"ERRO: o PMS nao respondeu em {PMS} (HTTP {cod}). "
                 f"Rode na VM do Non-RT RIC ou ajuste a variavel PMS.")
    alvo = next((r for r in corpo.get("rics", []) if r.get("ric_id") == ric), None)
    if not alvo:
        sys.exit(f"ERRO: o RIC '{ric}' nao esta cadastrado. Veja docs/conectar-near-rt-ric.md.")
    if alvo.get("state") != "AVAILABLE":
        sys.exit(f"ERRO: o RIC '{ric}' esta '{alvo.get('state')}', nao AVAILABLE.")
    if str(tipo) not in [str(t) for t in alvo.get("policytype_ids", [])]:
        sys.exit(f"ERRO: o tipo de politica {tipo} nao existe no RIC '{ric}'. "
                 f"Crie-o antes (docs/gerar-conflitos-rapp.md, passo 1).")


def cria_politica(ric, tipo, policy_id, service_id, dados):
    """Cria ou atualiza uma politica A1. Retorna True em caso de sucesso."""
    corpo = {"ric_id": ric, "policytype_id": str(tipo), "policy_id": policy_id,
             "service_id": service_id, "transient": False, "policy_data": dados}
    cod, resp = _req("PUT", "/policies", corpo)
    marca = "criou" if cod == 201 else ("atualizou" if cod == 200 else f"FALHOU ({cod})")
    print(f"  [{service_id}] {policy_id} -> {marca}: {json.dumps(dados)}")
    if cod not in (200, 201):
        print(f"    resposta: {resp}")
    return cod in (200, 201)


def remove_com_prefixo(prefixo):
    """Apaga todas as politicas cujo policy_id comeca com o prefixo dado."""
    cod, corpo = _req("GET", "/policies")
    ids = corpo.get("policy_ids", []) if cod == 200 and isinstance(corpo, dict) else []
    n = 0
    for pid in ids:
        if pid.startswith(prefixo):
            _req("DELETE", "/policies/" + pid)
            n += 1
    print(f"Removidas {n} politica(s) com prefixo '{prefixo}'.")
