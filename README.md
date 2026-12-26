# FAS1 0.1 — Full AI Scaling 1

Upscaling externo em tempo real para Windows 10 (1903 ou mais novo), x64, GPU com DirectX 11.

**Esta versão ainda não usa IA.** É a base: captura, reconstrução espacial clássica e exibição.

## Uso
1. Abra o jogo em **janela** ou **janela sem bordas**, na resolução menor (ex.: 1280x720).
2. Abra `FAS1.exe`, escolha a janela, o modo e clique em **Iniciar**.
3. **Ctrl+Alt+S** para parar. Escolha modo e nitidez antes de iniciar.

- Quality: bicúbico Catmull-Rom com anti-halo + nitidez adaptativa.
- Performance: bilinear + nitidez adaptativa.
- A saída é sempre a resolução do monitor onde está o jogo.

## Compilar localmente
Visual Studio 2022 (C++ para desktop, Windows SDK) e CMake; execute `build.bat`.
Sem isso, use a aba **Actions** do GitHub. Sem DLLs extras: distribua o `FAS1.exe`.

## Limitações
- Tela cheia exclusiva não é suportada.
- O clique do mouse não é remapeado para a imagem ampliada: menus com cursor ficam desalinhados.
- O Windows 10 pode mostrar uma borda amarela de captura.
- Jogos com anti-cheat ou proteção podem bloquear ou não permitir o uso. Não há injeção.
- O FPS no título é o de quadros processados. Latência e VRAM ainda não são medidas.
