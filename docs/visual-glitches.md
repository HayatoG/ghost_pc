# Defeitos visuais: diagnóstico e estado

> **Estudo de caso / Case study:** o projeto é só um estudo de caso, desenvolvido no tempo disponível do autor, quando possível. / The project is only a case study, developed in the author's available time, when possible.

Como comparamos (01/12/2026): a rota longa (`pad_scripts/gameplay_30fps.txt`, relógio do convidado, sem limitador) gera as mesmas
capturas com o renderizador de CPU (`PS2X_GS=cpu-bands`, a referência) e com o `hw` (`PS2X_GS_HW_CPUFRAME=1`), e
`../tools/image_regress.py` compara uma a uma. Quando os dois concordam e a imagem parece errada, o árbitro é o PCSX2 (capturas de
uma rodada anterior em `logs/pcsx2_g`, com o BIOS do usuário, só local). Nenhuma captura entra no git.

| Defeito | Onde | Causa | Estado |
|---|---|---|---|
| Franjas verde/magenta em tudo que brilha (lâmpadas do holofote, emblema do peito, bordas claras) | CPU e `hw` | UV de sprite truncado e amostrado no centro do pixel (abaixo) | **corrigido** (01/12) |
| Halo do holofote mais fraco no `hw` | só `hw` | mistura `Cd·Ad` (fator = alfa do destino sobre 128, até ~2,0) aproximada pela mistura fixa do D3D (alfa/255, até 1,0) | **corrigido** (01/12): mistura no shader (abaixo) |
| Linha horizontal escura curta em algumas cenas de corte (ex.: `q07500`, linhas 364–365, ~60–80 px) | CPU e `hw` | **conteúdo do vídeo MPEG** (já está no quadro decodificado); o GS desenha certo | não é defeito do port (falta só conferir com um decodificador de referência) |
| Faixas e blocos coloridos na água, árvores faltando, "espeto" e cerca soltos no céu, morros incompletos (rota do cais) | CPU e `hw` | `DIRECT` do VIF1 cortado entre blocos de DMA tratado como continuação de imagem; o GIF lia dados como tags (abaixo) | **corrigido** (01/12) |

Capturas do `hw` sem `PS2X_GS_HW_CPUFRAME` (desde 01/12): um `shot` do script do gamepad marca o `Present` daquele vsync
(`GSPresentationRequest::capture`) e o `hw` lê da GPU a superfície exibida, na grade de 1x. A captura mostra o que a janela mostra,
sem a escrita de volta de todos os alvos que o `CPUFRAME` faz a cada quadro (que sincroniza a memória local e poderia esconder
defeitos de sincronização). Na rota longa essas capturas batem com a CPU: o que parecia lixo só do `hw` na janela era a água,
que a CPU desenha igual.

## Franjas verde/magenta: a matriz de cor do fim do quadro

No fim de cada quadro o jogo aplica uma matriz de cor 3×3 em blocos de 64×32 pixels do buffer principal (`FBP 0xA0`):

1. 192 sprites leem o próprio buffer de 32 bits como textura **PSMT8** (`TBP 0x1400`, `TPSM 0x13`, `TFX` decal) e escrevem em
   `FBP 0x180` três ladrilhos 64×32: em cada um, a CLUT transforma o byte de **um** canal (R, G ou B) em cinza.
2. Três sprites somam os ladrilhos de volta no buffer (`ALPHA 0x68` = Cs·FIX + Cd, cor do vértice como peso): pesos
   `(0x68,0x09,0x0b)`, `(0x11,0x7d,0x16)` e `(0x02,0x03,0x7b)` sobre 128.

Para pegar o byte certo de cada pixel, os sprites usam 3 linhas de texel por linha de tela: `V` de 0,5 a 18,5 em 6 linhas. O GS
avalia o UV de um sprite na coordenada **inteira** do pixel, a partir das posições e UV **exatos** dos vértices
(`t(X) = tA + (X − xA)·(tB − tA)/(xB − xA)`; o mesmo no `GSRasterizer::DrawSprite` do PCSX2), e lê as linhas 0, 3, 6…

Os dois backends truncavam o UV para texel inteiro (`v >> 4`) e amostravam no centro do pixel (`X + 0,5`). Com mapeamento 1:1 as
duas aproximações se cancelam, por isso nada mais parecia errado; aqui liam as linhas 1, 4, 7…, isto é, o byte de outro canal ou de
outro pixel. O ladrilho do G (peso 0x7d na saída verde) saía deslocado em relação aos outros dois: verde de um lado das bordas
claras, magenta do outro. As tabelas de swizzle PSMT8 foram conferidas contra as do PCSX2 e são iguais; não eram a causa.

Correção: `include/runtime/gs/gs_sprite_uv.h` calcula o mapeamento exato; `GSCpuBackend::DrawSpriteTextured` o usa por coluna/linha
e o `GSHwBackend` dá a cada canto do quad o valor do GS meio pixel antes (o D3D interpola no centro do pixel). Como cada coordenada
segue o seu vértice, um sprite dado da direita para a esquerda sai espelhado, como no PCSX2.

Verificado: capturas `g07800`–`g09300` no `hw` sem as franjas, lâmpadas e emblema iguais aos do PCSX2 (`logs/pcsx2_g/g0200.png`);
oráculo do fluxo do GS idêntico (md5 `9546272c…`), ou seja, a lógica do jogo não mudou. As cenas de corte mudam pouco
(PSNR 39–42 dB contra a versão anterior, diferenças finas em bordas).

## Halo do holofote

A cadeia de glow (`FBP 0x172 → 0x180 → 0x188…0x1AE`) desenha sprites pequenos que são textura e destino ao mesmo tempo, com meio
texel de deslocamento e blend aditivo. Primeira hipótese (descartada): a diferença viria de a CPU ler, dentro do mesmo sprite, o
que acabou de escrever, enquanto o `hw` lê uma cópia do começo do draw. O PCSX2 marca este jogo com `autoFlush: 1 # Fixes light
bloom intensity` (`GameIndex.yaml`, `SLES-53020`), mas o comentário do `autoflush` no código dele diz que a página da textura fica
no cache durante a primitiva, isto é, a semântica por primitiva do `hw`. Não era isso.

A referência decidiu: o PCSX2 com o **renderizador de software** (1x, BIOS do usuário, só local; teclas e capturas dirigidas pela
janela dele, `../tools/pcsx2_drive.ps1`) mostra o halo forte, como a nossa CPU. Medindo as superfícies da cadeia no harness
(`gsreplay hwcompare`), a diferença aparecia já nos primeiros alvos e o `hw` contava `approx_blend` > 0: nos alvos `0x1A0…0x1AE` a
cadeia usa `ALPHA 0x99` = `Cd·Ad/128` (o destino escalado pelo próprio alfa; `PS2X_GS_HW_VERBOSE=1` lista esses draws). No GS o fator é `Ad/128`, de modo que 0x80 vale 1,0 e o valor pode passar disso; a mistura fixa do D3D
só oferece `a/255`, no máximo 1,0, e o `MapBlend` aproximava. O halo saía com cerca de metade da intensidade.

Correção (`gs_hw_backend.cpp`, `F_SHBLEND`): quando a mistura não tem forma exata na mistura fixa e o slot de textura t0 está livre,
o backend copia a área coberta do alvo antes da primitiva (a mesma cópia de realimentação usada pela máscara de bits parcial) e o
pixel shader calcula `((A − B)·C >> 7) + D` em inteiros, com a mistura fixa desligada. Na cena de teste são 16 primitivas por quadro
(`shader_blend=16`, `approx_blend=0`).

Verificado: no harness as superfícies `0x1A0…0x1AE` passaram a bater com a CPU (~56 dB, erro máximo 6 de 255, onde antes a CPU dava
o dobro); na captura `q07628` o `hw` mostra o halo, próximo do PCSX2 em software (o dele ainda se estende um pouco mais à direita).

## Água do cais

Referência: PCSX2 com renderizador de software girando a câmera no começo da fase (`pad_scripts/pcsx2_sea.txt`, analógicos ligados
ao teclado só no `PCSX2.ini` local): a água é lisa e azul-escura. Nas nossas capturas (CPU e `hw`) aparecem faixas e blocos
coloridos sobre ela, perto do cais. Como os dois renderizadores concordam, a causa está numa parte comum (frontend, VU1,
tabelas de memória ou o próprio fluxo de comandos).

Descartado: `COLCLAMP = 0` (cor que dá a volta em vez de saturar). Os dois backends passaram a emular a volta (CPU: máscara de 8
bits na mistura; `hw`: a primitiva vai para a mistura no shader), mas na rota inteira o contador `color_wrap` ficou em 0: o jogo
não mistura com `COLCLAMP = 0`.

### Causa e correção (01/12)

Ferramentas: gravação do quadro do cais com o backend de CPU sem faixas (`PS2X_GS=cpu-thread`, `PS2X_GS_BANDS=off`,
`PS2X_GS_RECORD`; com faixas o gravador só vê as transferências) e dois comandos novos do `gsreplay`: `pixeltrace` (cada registro que
muda um pixel) e `touch` (transferências, desenhos e texturas num endereço de bloco).

1. O pixel da faixa vem de uma tira de triângulos da água que amostra uma textura CT32 64×64 em `TBP 0x2E40`. Essa área só recebia
   dois envios 16×16 por quadro; o resto era uma textura PSMT8 lida como cor de 32 bits, daí o ruído colorido.
2. Logo depois do segundo envio vinham dados de imagem "soltos" de 64 e 12 208 bytes (4 qwords de montagem A+D e 768 − 5 qwords de
   imagem): pacotes GIF lidos fora de ordem. Com `PS2X_GS_DEBUG` todas as tags cortadas estavam no PATH2 (`DIRECT` do VIF1).
3. O VIF1, quando um `DIRECT` terminava com uma tag IMAGE maior que ele, guardava "quantos qwords de imagem faltam" e consumia os
   bytes seguintes do fluxo VIF como imagem, com uma tag IMAGE inventada. Isso mistura dois casos: o `DIRECT` cortado pelo fim do
   bloco de DMA (o resto chega cru no bloco seguinte e o que importa é a contagem do `DIRECT`) e a tag GIF que continua no próximo
   `DIRECT` (os bytes seguintes são códigos VIF; quem guarda o estado da tag é o GIF). Também explica por que o parser GIF com estado
   (`PS2X_GS_GIF_STATE=1`, `docs/gs-threading.md` seção 4) quebrava a imagem: ele recebia a tag inventada como dado.

Correção: o VIF1 guarda o resto do `DIRECT` cortado e o encaminha cru; o parser GIF com estado por caminho virou o padrão
(`PS2X_GS_GIF_STATE=0` volta ao antigo); o atalho de pacote PACKED do PATH3 é ignorado se houver tag em andamento.

Verificado: rota longa no `hw` com capturas da GPU: água lisa como no PCSX2, árvores que faltavam aparecem (`g09000`, `g09300`,
`g09600`, `g15300`), a cerca e o "espeto" soltos no céu somem, morros e prédios completos (`g19200`); o resto da rota igual. Oráculo
do fluxo do GS determinístico (duas rodadas idênticas; novo md5 `f4e6cffd993a215d2508ecc295bf2de5`, 8400 linhas: muda desde o boot
porque os pacotes do PATH2 chegam ao frontend sem a tag inventada).

### Linha escura nas cenas de corte (01/12): é do vídeo

A cena do rosto da Major é um vídeo MPEG: cada quadro chega como 840 envios 16×16 CT32 para `TBP 0x31e0` (640×336), vindos
do HLE de `sceMpeg` com FFmpeg (`Kernel/Stubs/MPEG.cpp`, sem reescala). A linha já está nessa textura, em três trechos de
1 pixel (linhas 292, 293 e 294 da textura; x 473..639, 106..167 e 0..81), igual em ~20 quadros de vídeo seguidos, com uma
linha clara paralela ~14 linhas acima (parece a junta do piso, serrilhada na origem). `gsreplay pixeltrace` não acha
primitiva que escureça esses pixels; um modelo bilinear do GS aplicado à textura bate com o buffer da CPU (erro médio
0,33/255). A cópia para o display (`lin=0`, v = 0,5 + y·0,875) duplica a linha 319 do buffer em 364–365, por isso ela chama
atenção. A captura da CPU tinha as linhas em pares (metade da resolução vertical), o que explicava o x diferente entre CPU e
`hw`. Ferramenta nova: `gsreplay cpudump`. Pendente: decodificar o mesmo quadro com um decodificador de referência.

### CPU mostrava só metade das linhas (01/12)

O jogo usa SMODE2 INT=1/FFMD=0 (modo de campo). O backend de CPU (`applyFieldPresentation`, `gs_cpu_backend.cpp`) mostrava
um campo só, com cada linha dobrada ("bob"): metade da resolução vertical na janela e nas capturas, e tremor de 1 linha a
cada vsync. Num monitor progressivo, o fiel é o quadro inteiro ("weave"), que o `hw` já mostrava (o jogo desenha a 30
quadros/s, os dois campos vêm do mesmo quadro). Agora o padrão é o quadro inteiro; `PS2X_GS_FIELD_BOB=1` volta ao antigo.
Medido na cena curta (`regress_scene3d.txt`), CPU contra `hw`: q07300 33,2 → 72,9 dB, q07500 36,8 → 74,3 dB, q07564
40,4 → 47,0 dB, q07628 33,0 → 45,7 dB; pares de linhas iguais na cena 3D: 255 → 0. Só muda a apresentação: o fluxo do GS
(oráculo) não muda.

## Menus que reiniciavam a animação (01/12): cadeia de DMA cortada

Sintoma: no menu principal e no menu de pausa, itens, textos, logo e anéis sumiam um a um e voltavam, em intervalos
irregulares, como se a animação de entrada e saída se repetisse. Reproduzido sem apertar nada, igual nos três
renderizadores, com e sem a thread do VU1, a 50 e 60 Hz e já nos executáveis de 04 e 05/11. No PCSX2 o menu fica parado.

Causa: o runtime limitava cada cadeia de DMA (modo 1, `ps2_memory.cpp`) a **4096 tags** e descartava o resto sem
avisar. O menu desenha o fundo de hexágonos primeiro, na mesma cadeia; quando os hexágonos crescem, o fim da lista
(camada de linhas de varredura, barras, textos, logo, anéis) passa do limite. A "animação" era o ponto de corte
andando para trás e para a frente.

Como foi achado:

1. Rastreio temporário da tarefa do título (`0x00229218`, estado em `+0x124`) e do objeto do menu (`0x001F38F4`,
   `$a0`; estado em `+0x4480`, progresso das janelas em `+0x4374`/`+0x43BC`): com o menu sumindo, o estado fica parado
   em `0x4e0` e o progresso em 1,0. O jogo não fecha o menu.
2. `PS2X_GS_DUMP_VSYNC` num quadro com e noutro sem menu: o quadro sem menu não tem nenhum desenho do menu e tem sempre
   3240 desenhos, terminando no meio do fundo.
3. Limite de 4096 encontrado em `ps2_memory.cpp`; com o limite antigo o menu de pausa quebra do mesmo jeito.

Correção: o DMAC do PS2 não tem esse limite. Ficou só uma proteção contra cadeia em laço (2^20 tags ou 64 MiB), que
registra `[dmac] runaway chain cut` no log do jogo.

Verificado: título (vsync 2850-4370), menu principal (4700-6740, `pad_scripts/menu_main.txt`) e menu de pausa
(9640-10840, `pad_scripts/menu_pause.txt`) completos e parados nas capturas; nenhuma linha `[dmac]`. Oráculo do fluxo
do GS determinístico; novo md5 `f786d81549004f1778fcf0fd09d0b4f1` (8400 linhas). Em relação a `f4e6cffd…` mudam só as
linhas 2709-3539, as dos menus que antes saíam cortados; a cena 3D é idêntica.
