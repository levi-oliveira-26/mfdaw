# M.F. DAW — itens fora do MVP

Decisão: nada abaixo tem código parcial, stub ou botão desativado no repositório.

| Item | Por que ficou de fora | Caminho sugerido |
|---|---|---|
| Exportar WAV (bounce offline) | Precisa renderizar o `MainProcessor` fora do tempo real; só dá para validar com build completo + dispositivo de áudio. Sem isso não daria para testar com segurança. | Renderizador offline que reaproveita os sequenciadores/`MasterChannel` em blocos, escrevendo com `juce::WavAudioFormat` fora da audio thread. |
| Hosting de plugins VST3 externos (RF05–RF09: cadeia de efeitos, roteamento) | Depende de `AudioPluginFormatManager`/scan e de sandbox de plugins; risco alto para a audio thread e dependência externa. | Inserts por faixa via grafo (`AudioProcessorGraph`) criado na message thread, trocado por fila lock-free. |
| Aviso de alterações não salvas ao fechar a janela | O botão Novo/Abrir já confirma; fechar a janela do Standalone depende do `StandaloneFilterWindow`. | Sobrescrever `closeButtonPressed` da janela hospedeira. |
| Faixas duplicadas do mesmo tipo com ganho/Mudo/Solo independentes | Hoje Bateria/Harmonia/Melodia do mesmo tipo dividem um barramento; só a primeira responde ao Mudo/Solo. | Um barramento por faixa no `MainProcessor`. |
| Solo do Master | A regra atual (Solo cancela Mudo) existe no motor, mas o Mixer só expõe Mudo no Master, que é o comportamento esperado de uma mesa. | Remover `masterSolo` do `ProjectState`/motor numa limpeza futura. |
