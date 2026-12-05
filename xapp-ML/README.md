# xapp-ML

O `xapp-ML` implementa o **MLxApp** (xApp legítimo baseado em ML) do simulador **CHORD** para os gNBs simulados pelo módulo ns-3 NORI (`nori-cmf.cc`) e o Conflict Manager [`ric-plt-conflictmgr-iacm`](../ric-plt-conflictmgr-iacm).

## O que ele faz

1. Assina a função RAN Function ID 200 (KPM) em todo nó E2 registrado.
2. A cada `RIC_INDICATION` de uma célula, lê `RRU.PrbUsedDl` e `RRU.PrbAvailDl` para obter a carga real (`true_load`) e consulta a estimativa de carga publicada no namespace `kpimon` do SDL (chave `load:<cell_id>`), usando `true_load` como fallback se a chave não existir.
3. Calcula o risco (`load_estimate - 0.5`) e propõe passos de `±1 dB` em `HOMeasurementOffset` (CIO, limitado a `[-6, +6] dB`):
   - `risk > 0.1` -> `max(-6.0, current_cio - 1.0)`
   - `risk < -0.1` -> `min(6.0, current_cio + 1.0)`
4. Quando o novo CIO difere do valor atual, submete a decisão ao CMF (`POST /ric/v1/cmf/evaluate`, com `source: "ML"`) e, se permitida, envia a `RIC Control Request` (RAN Function ID 300).

## Variáveis de ambiente

| Variável | Padrão | Descrição |
|---|---|---|
| `CMF_EVALUATE_URL` | `http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate` | Endpoint de avaliação do CMF |
| `CMF_CONTROL_TIMESPAN_MS` | `500` | Duração de vigência da decisão (`controlTimespan`) |
| `CMF_SOURCE_NAME` | `ML` | Identificador `source` enviado ao CMF |
| `SDL_KPIMON_NAMESPACE` | `kpimon` | Namespace SDL de onde lê `load:<cell_id>` |
