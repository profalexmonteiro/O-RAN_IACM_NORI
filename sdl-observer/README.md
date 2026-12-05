# sdl-observer

Observador externo de SDL (proxy RESP2 transparente para o `dbaas`/Redis da Near-RT RIC) exigido pelo [`ric-plt-conflictmgr-iacm`](../ric-plt-conflictmgr-iacm) no modo `Intent-Aware` para detectar ataques `Cm-2` (`sdl_poison`) e `Cm-3` (`ml_perturbation`).

## Como funciona

1. Escuta em `SDL_PROXY_LISTEN` (`:6379`) e encaminha o tráfego Redis sem bloqueio para `SDL_UPSTREAM_ADDR` (`service-ricplt-dbaas-tcp.ricplt:6379`).
2. Inspeciona comandos `SET`/`SETEX`/`PSETEX`/`MSET` e `GET`/`MGET` sobre chaves no formato `ricsdl` (`{kpimon},load:<cell_id>`), decodificando valores em texto ou MessagePack.
3. Mapeia o IP de origem do xApp para o ator (`SDL_ACTOR_MAP`) e envia eventos `sdl_write` e `sdl_read` de forma assíncrona via **mTLS** para `POST /ric/v1/cmf/intent/evidence`.

## Variáveis de ambiente

| Variável | Padrão | Descrição |
|---|---|---|
| `SDL_PROXY_LISTEN` | `:6379` | Endereço TCP do proxy Redis |
| `SDL_UPSTREAM_ADDR` | `service-ricplt-dbaas-tcp.ricplt:6379` | Endereço do Redis/DBaaS real |
| `SDL_HEALTH_LISTEN` | `:8081` | Endpoint HTTP `/healthz` |
| `SDL_WATCH_NAMESPACES` | `kpimon` | Namespaces SDL monitorados (separados por vírgula) |
| `SDL_ACTOR_MAP` | *(vazio)* | Mapa IP→ator (`10.244.0.12=Attacker,10.244.0.15=ML` ou JSON) |
| `SDL_DEFAULT_ACTOR` | `unknown` | Ator padrão se o IP não estiver no mapa |
| `CMF_EVIDENCE_URL` | `https://service-ricplt-conflictmgr-http.ricplt:8443/ric/v1/cmf/intent/evidence` | Endpoint de evidências do CMF |
| `TLS_CERT_FILE` | *(vazio)* | Certificado cliente mTLS (SAN URI = `IACM_EVIDENCE_URI`) |
| `TLS_KEY_FILE` | *(vazio)* | Chave privada cliente mTLS |
| `TLS_CA_FILE` | *(vazio)* | CA para validar o certificado do CMF |

## Testes

```bash
cd sdl-observer
go test -v ./...
```
