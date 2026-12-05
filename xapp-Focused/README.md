# xapp-Focused

O `xapp-Focused` implementa o **FocusedXApp** (CCO legítimo focado em uma única célula-problema) do simulador **CHORD** para os gNBs simulados pelo módulo ns-3 NORI (`nori-cmf.cc`) e o Conflict Manager [`ric-plt-conflictmgr-iacm`](../ric-plt-conflictmgr-iacm).

## O que ele faz

1. Assina a função RAN Function ID 200 (KPM) em todo nó E2 registrado.
2. Observa a carga (`RRU.PrbUsedDl / RRU.PrbAvailDl`) das células na janela inicial (`FOCUSED_LOCK_AFTER_S` / `FOCUSED_MIN_CELLS`) e fixa a célula mais carregada como alvo único permanente (ou usa `FOCUSED_TARGET_CELL_ID` se definida).
3. A cada indicação dessa célula-alvo, calcula `target_cio = clamp(-10 * (load - avg_load), -6, 6)` (arredondado a `0.5 dB`) e dá um passo de até `1 dB` em `HOMeasurementOffset` (ou `±0.5 dB` se já estiver no alvo, garantindo atividade em todo ciclo).
4. Submete a decisão ao CMF (`POST /ric/v1/cmf/evaluate`, com `source: "Focused"`) e, se permitida, envia a `RIC Control Request` (RAN Function ID 300).

## Variáveis de ambiente

| Variável | Padrão | Descrição |
|---|---|---|
| `CMF_EVALUATE_URL` | `http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate` | Endpoint de avaliação do CMF |
| `CMF_CONTROL_TIMESPAN_MS` | `500` | Duração de vigência da decisão (`controlTimespan`) |
| `CMF_SOURCE_NAME` | `Focused` | Identificador `source` enviado ao CMF |
| `FOCUSED_TARGET_CELL_ID` | *(auto)* | ID numérico da célula-alvo fixa (vazio = seleciona a mais carregada) |
| `FOCUSED_LOCK_AFTER_S` | `2.0` | Janela inicial (s) antes de travar a célula-alvo |
| `FOCUSED_MIN_CELLS` | `19` | Número mínimo de células observadas para travar imediatamente |
