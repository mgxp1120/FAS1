# FAS1 0.4 — Full AI Scaling 1

Upscaling externo em tempo real para Windows 10 (1903 ou mais novo), x64, GPU com DirectX 11.

O modo **IA** usa FSRCNN-small x2 (Apache 2.0, Saafke/FSRCNN_Tensorflow) na luminância, em compute shaders. A inicialização da IA agora é sob demanda: ela só sobe quando o modo IA é realmente usado.

## Uso
1. Abra o jogo em **janela** ou **janela sem bordas**, na resolução menor (ex.: 1280x720).
2. Abra `FAS1.exe`, escolha a janela, o modo e clique em **Iniciar**.
3. **Ctrl+Alt+S** para parar. Escolha modo e nitidez antes de iniciar.

- Quality: bicúbico Catmull-Rom com anti-halo + nitidez adaptativa.
- Performance: bilinear + nitidez adaptativa.
- IA: FSRCNN-small x2.
- A saída é sempre a resolução do monitor onde está o jogo.

## Compilar localmente
Visual Studio 2022 (C++ para desktop, Windows SDK) e CMake; execute `build.bat`.
Sem isso, use a aba **Actions** do GitHub. Sem DLLs extras: distribua o `FAS1.exe`.

## Limitações
- Tela cheia exclusiva não é suportada.
- O cursor é redesenhado sobre a imagem ampliada e fica preso à janela do jogo; Alt+Tab libera.
- O Windows 10 pode mostrar uma borda amarela de captura.
- Jogos com anti-cheat ou proteção podem bloquear ou não permitir o uso. Não há injeção.
- Ctrl+Alt+F mostra ou oculta o contador. Ele mede captura e saída, não o FPS interno do jogo.
- Se a GPU não suportar os formatos typed UAV usados pela IA, o modo neural entra em estado incompatível e o modo clássico continua disponível.
