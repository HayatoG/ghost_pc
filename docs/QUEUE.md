# QUEUE — o que fazer, em ordem

> **PROPOSTA, ainda não aprovada.** A ordem é do dono do projeto. Enquanto este aviso estiver aqui, o agente não escolhe item sozinho.

Cada item tem um gate verificável. Trabalhar no primeiro desmarcado; itens novos entram no fim.

- [ ] 1. Rodar `tools/check.py` e `tools/regress.ps1 -Scenario menu` na árvore completa. **Gate:** ambos com saída 0 (ou diferença explicada).
- [ ] 2. Conferir a contagem de ocorrências no `lazy_vu0_mac.py`. **Gate:** falha com erro quando a contagem difere da esperada.
- [ ] 3. Medir `/fp:fast` contra `/fp:strict` (capturas e vsync/s). **Gate:** diferenças contadas e decisão registrada (Q2).
- [ ] 4. Fuzzer diferencial de FPU/VU0/MMI contra referência independente, a escolher (Q3). **Gate:** relatório de divergências em `tests/differential/`.
- [ ] 5. Comparação de quadro 1× com o PCSX2 em cenas fixas. **Gate:** métrica por cena registrada.
- [ ] 6. Desempenho da cena 3D. **Gate:** 50 vsync/s sem mudar as capturas da regressão.
