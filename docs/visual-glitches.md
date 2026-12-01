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
| Linha horizontal escura curta em algumas cenas de corte (ex.: `q07500`, abaixo do rosto) | CPU e `hw` | não investigada | pendente |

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
