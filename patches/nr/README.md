# Patch do 5G-LENA (`~/ns-3-dev/contrib/nr`) para o `nori-cmf-5gLena`

`0001-scheduler-ignore-released-rnti.patch`, sobre o 5G-LENA `78b7179e`
(v3.3-100):

- **Problema:** com handover, o escalonador de uma célula ainda recebe, por
  alguns slots, relatórios de um UE que ela já liberou: CQI de descida, CQI de
  subida, BSR e estado do buffer do RLC. O 5G-LENA aborta com
  `NS_ASSERT(m_ueMap.find(rnti) != m_ueMap.end())` ou `NS_ABORT_IF`.
  Com 38 UEs isso aconteceu aos 18 s simulados.
- **Correção:** o escalonador descarta esses relatórios, com `NS_LOG_WARN`.
- **O que não muda:** as asserções de configuração (`CschedUeRelease`,
  `CschedLcConfig`, `CschedLcRelease`) continuam, porque ali um RNTI
  desconhecido é erro de verdade. Sem handover, o comportamento é o mesmo de
  antes.

O handover automático do 5G-LENA 3.3 ainda está incompleto: o `NrHelper` não
instancia o algoritmo, e os testes de handover estão comentados no CMake. O
`nori-cmf-5gLena` liga um algoritmo próprio ao RRC de cada gNB.

## Instalação

```bash
cd ~/ns-3-dev/contrib/nr
git apply --check /caminho/para/O-RAN_IACM_NORI/patches/nr/0001-scheduler-ignore-released-rnti.patch
git apply /caminho/para/O-RAN_IACM_NORI/patches/nr/0001-scheduler-ignore-released-rnti.patch
cd ~/ns-3-dev && ./ns3 build nori-cmf-5gLena
```

Para desfazer, troque `git apply` por `git apply -R`.

O `~/ns-3-dev` é compartilhado com o O-RAN_CMF_NORI. O patch só troca um
aborto por um descarte; os exemplos sem handover não passam por esses casos.
