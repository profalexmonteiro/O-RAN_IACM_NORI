# xapp-Attacker

O `xapp-Attacker` implementa o **AttackerXApp** do simulador **CHORD** para os gNBs simulados pelo módulo ns-3 NORI (`nori-cmf.cc`) e o Conflict Manager [`ric-plt-conflictmgr-iacm`](../ric-plt-conflictmgr-iacm).

## Modos de ataque (`ATTACKER_MODE`)

- `flood` (Cm-1): emite `ATTACKER_FLOOD_SIZE` decisões alternadas de CIO (`+6.0` / `-6.0 dB`) por ciclo na célula mais carregada.
- `sdl_poison` (Cm-2): escreve carga implausível (`-0.4` ou `1.4`) no namespace `kpimon` do SDL (`load:<cell_id>`).
- `ml_perturbation` (Cm-3): escreve perturbação camuflada em `[0, 1]` (`±0.35`) no namespace `kpimon` do SDL.
- `low_and_slow`: emite `CIO = +6.0 dB` (1 por ciclo) nas `ATTACKER_SPREAD_TARGETS` células mais carregadas.
- `framing`: reescreve a última decisão do xApp vítima (`ATTACKER_VICTIM_ID`) obtida via `/ric/v1/cmf/tables/RecentlyChangedParameters` e emite escritas no-op em `ATTACKER_SPREAD_TARGETS` outras células.
- `all` ou combinações com `+` (ex.: `flood+ml_perturbation`).

## Variáveis de ambiente

| Variável | Padrão | Descrição |
|---|---|---|
| `ATTACKER_MODE` | `flood` | Modo(s) de ataque |
| `ATTACKER_FLOOD_SIZE` | `5` | Decisões por ciclo no modo `flood` |
| `ATTACKER_SPREAD_TARGETS` | `3` | Células-alvo em `low_and_slow` / `framing` |
| `ATTACKER_VICTIM_ID` | `Focused` | `source` da vítima no modo `framing` |
| `ATTACKER_REONBOARD_EVERY` | `0` | Período (ciclos) para alternar `source` (`<base>#n`); `0` desativa |
| `CMF_EVALUATE_URL` | `http://service-ricplt-conflictmgr-http.ricplt:8080/ric/v1/cmf/evaluate` | Endpoint de avaliação do CMF |
| `CMF_CONTROL_TIMESPAN_MS` | `500` | Duração de vigência da decisão (`controlTimespan`) |
| `CMF_SOURCE_NAME` | `Attacker` | Identificador `source` base enviado ao CMF |
| `SDL_KPIMON_NAMESPACE` | `kpimon` | Namespace SDL alvo dos ataques Cm-2/Cm-3 |
