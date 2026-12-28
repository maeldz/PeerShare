# PeerShare

Transferência direta de arquivos e pastas entre dois PS5 na mesma rede local. Extraído do ProsperoMgr (aba "Entre dispositivos"), como projeto separado, com ELF próprio.

Use apenas para copiar entre consoles seus conteúdos que você tem direito de copiar.

## Build

```sh
export PS5_PAYLOAD_SDK=/caminho/para/ps5-payload-sdk LLVM_CONFIG=/caminho/para/llvm-config
make
```

Saída: `build/PeerShare.elf`.

- `MODERATOR_KEYS`: chaves públicas dos moderadores em quem o console confia (veja [catalog/README.md](catalog/README.md)). `make MODERATOR_KEYS=` gera uma build sem moderação, só com a allowlist.
- `CATALOG_URL`: de onde vêm as listas assinadas (padrão: `catalog/signed/` deste repositório no GitHub).
- `TRACKER_URL`: tracker para peers em outras redes.

As imagens da tela inicial do app (`app/sce_sys/pic0.dds`, `pic1.dds`) são geradas: `python3 app/art/make_home_art.py` (precisa de `rsvg-convert`, numpy e Pillow).

## Uso

1. Envie o ELF ao elfldr (porta 9021), como o ProsperoMgr. Ele substitui a instância em execução.
2. Abra `http://<ip-do-ps5>:7173/` no navegador de um computador da mesma rede.
3. No PS5 que tem os arquivos: digite o caminho da pasta ou do arquivo e clique em **Compartilhar**. Anote o código.
4. No PS5 que recebe: informe o endereço do outro PS5, a porta (7173), o código e a pasta de destino. A pasta de destino precisa existir.

## Ícone na tela inicial

Na primeira execução, o PeerShare grava `/data/homebrew/PeerShare.exfat` se o app `PSHR00001` não estiver instalado. O ShadowMount+ monta essa imagem e adiciona o ícone PeerShare, que abre `http://127.0.0.1:7173/` no navegador. É um app de atalho (`applicationCategoryType` 65536, `deeplinkUri`), como o ícone do ProsperoMgr, por isso o `eboot.bin` é só um marcador.

Fontes em `tools/tile/`: `sce_sys/param.json`, `sce_sys/icon0.png`, `make-tile.sh` (Linux, root, gera a imagem) e `gen_tile_image.py` (embute a imagem em `source/backend/src/bundled_tile_image.cpp`).

## App nativo (PPSA99173)

`app/` é a interface do PeerShare como app de tela cheia, navegado pelo controle. Foi feito com o [PS5 React](https://github.com/JVK3R/ps5-react), o framework do Jobee'sLair, e por isso é GPL-3.0-or-later, com o termo de atribuição "PS5 React - created by half144 and PS5 React contributors". A fonte Exo 2 é OFL (`app/notices/`).

- Abas:
  - **Explorar**: grade de capas, busca por nome ou ID e ficha do título com o botão Baixar.
  - **Downloads**: o download atual com velocidade e tempo restante, pausar, continuar e cancelar (dois toques, apaga o parcial), a fila e o histórico.
  - **Neste PS5**: o que este console compartilha.
- Quem baixa é o payload, não o app. Fechar o app ou abrir um jogo não interrompe nada, e a fila (`/data/PeerShare/queue.json`) continua sozinha, inclusive depois que o payload reinicia.
- Ao abrir, o app procura o serviço em `127.0.0.1:7173`. Se não estiver rodando, manda o `payload/PeerShare.elf` que vem junto para o elfldr (porta 9021).
- As capas são o `icon0.png` de cada título, servido por `GET /api/peer/catalog/icon?title=` do console de origem. A rota usa `/user/appmeta/<ID>/` ou lê de dentro da imagem ou pasta.
- Build: `make` (payload), `cp build/PeerShare.elf app/payload/`, `python3 app/art/make_home_art.py`, depois em `deps/ps5-react`: `python3 tools/cli.py build --app-dir <PeerShare>/app`. O resultado em `dist/PPSA99173` vira uma imagem exFAT em `/data/homebrew`.
- O ícone antigo que abria o navegador (PSHR00001) só é instalado por builds com `-DPEERSHARE_WEB_TILE`.

## Atualizar

Um PeerShare novo pede ao que já está rodando para encerrar (`POST /api/peer/quit` em 127.0.0.1) antes de abrir a porta. Versões anteriores a esta não têm essa rota: para trocar uma delas, reinicie o PS5 antes de enviar o ELF.

## Catálogo na rede

Cada PS5 com PeerShare serve automaticamente os títulos aprovados no [catálogo moderado](catalog/README.md) (e, se existir, na própria allowlist). Os outros PS5 da mesma rede veem esses títulos na interface e escolhem o que baixar. Não precisa código.

- Quem identifica os títulos é o ShadowMount+ (API em `127.0.0.1:10101`, `POST /api/v1/games`). Assim entra qualquer formato que ele reconhece: imagens `.exfat`, `.ffpkg`, `.ffpfs` e `.ffpfsc`, pastas com `sce_sys/param.json` e pacotes instalados (`/user/app/<ID>/app.pkg`). Se o ShadowMount+ não responder, o PeerShare procura sozinho em `/data/homebrew` por imagens `.exfat`, pacotes `.pkg` e pastas de título.
- Descoberta: o PeerShare testa a porta 7173 em todos os endereços da sub-rede local (no máximo o /24). Também dá pra informar endereços na interface.
- A lista mostrada esconde os títulos que este console já tem (conhecidos pelo ShadowMount+, em `/data/homebrew` ou instalados em `/user/app`) e os títulos fora da allowlist deste console.
- Ao baixar, o remetente calcula o SHA-256 de cada arquivo na primeira vez. Os hashes ficam em `/data/PeerShare/hash-cache.tsv`, então uma imagem grande só é lida inteira uma vez. O receptor verifica cada arquivo antes de usá-lo.
- Destino: imagens e pastas vão para `/data/homebrew`, onde o ShadowMount+ monta e instala sozinho. Pacotes vão para `/data/PeerShare/packages/<ID>.pkg` e o PeerShare pede ao ShadowMount+ para instalar (`POST /api/v1/packages/install`).
- Nada é sobrescrito: se o destino já existir, o download é recusado antes de começar.

### Peers em outras redes (tracker)

Fora da LAN, a descoberta usa um tracker. A URL vem embutida na build: `make TRACKER_URL=http://host:7173`; o padrão atual é o servidor de teste. `make TRACKER_URL=` gera uma build só LAN.

- Ao procurar, o PS5 faz `GET <tracker>/api/tracker/peers` e testa esses hosts como os da LAN. Só endereços IPv4 unicast públicos ou de LAN são aceitos, no máximo 16.
- O PS5 não se anuncia: atrás de CGNAT ninguém de fora conseguiria baixar dele.
- O tracker e um peer de internet rodam na versão Linux (`tools/linux/build.sh`, que gera `build/peershare-linux`). É o mesmo motor, as mesmas rotas e a mesma página do PS5.
  - `PEERSHARE_TRACKER=1` liga o tracker.
  - `PEERSHARE_PUBLIC_HOST` lista a própria máquina.
  - `PEERSHARE_TRACKER_URL` anuncia o peer a um tracker em outro lugar a cada 2 min.
  - O tracker grava o IP de origem do anúncio, não um IP informado, e cada entrada expira em 10 min.
  - Estado e títulos ficam em `/data/PeerShare` e `/data/homebrew`, como no console.

## Catálogo moderado

Com `MODERATOR_KEYS` na build (o padrão), só aparecem, são servidos e são aceitos títulos aprovados por um moderador: mesmo ID, tamanho e arquivos. O receptor compara os arquivos com a aprovação antes de gravar qualquer coisa. As listas assinadas vêm deste repositório (`CATALOG_URL`), ficam salvas em `/data/PeerShare/catalogs/` e são atualizadas a cada busca e a cada 10 minutos. Como propor, aprovar e moderar: [catalog/README.md](catalog/README.md).

## Lista de títulos (allowlist)

Com moderação, `/data/PeerShare/allowlist.txt` é opcional: se existir, restringe ainda mais o catálogo deste console. Sem moderação (`make MODERATOR_KEYS=`), só são servidos e recebidos títulos cujo ID está nela. Para baixar de outro PS5, o título precisa estar na lista dos dois consoles.

Formato: um title ID por linha (4 letras e 5 números, como o ShadowMount+ exige), opcionalmente seguido de espaço e um rótulo. Linhas que começam com `#` são comentários. Letras minúsculas são aceitas.

```text
# meus homebrews
PPSA99471  Jobee'sLair
PPSA00003  PeerShare Fake 3
```

Regras:

- Remetente: envia só títulos listados. Um título é uma imagem, um pacote ou uma pasta com `sce_sys/param.json` (ou `param.sfo`); a pasta vai inteira. Arquivos soltos que não são título e títulos fora da lista são pulados e contados em `skipped`. Se nada estiver na lista, o compartilhamento falha.
- Receptor: recusa a transferência inteira se o manifesto trouxer título fora da sua lista, ou arquivo que não pertence a nenhum título. Nada é criado em disco.
- Prova do ID: o receptor confere se o arquivo recebido diz ser o título que o manifesto anuncia. Para `.exfat` lê o `param.json` de dentro da imagem, para `.pkg` o content ID do cabeçalho, para pastas o `param.json`/`param.sfo`. Imagens UFS/PFS (`.ffpkg`, `.ffpfs`, `.ffpfsc`) só podem ser lidas montadas: quem confere o ID delas é o ShadowMount+, ao montar.
- O ID é declarado pelo próprio arquivo. A allowlist sozinha não impede que alguém rotule outro conteúdo com um ID listado; é isso que o catálogo moderado resolve.
- Sem moderação, lista vazia ou linha inválida: compartilhar e receber são recusados com mensagem de erro.
- A lista é lida a cada operação. Não é preciso reiniciar o app.

## API

| Método | Rota | Uso |
| --- | --- | --- |
| GET | `/api/peer/status` | Estado do compartilhamento e da recepção |
| POST | `/api/peer/share` | `{"path": "..."}` inicia o compartilhamento |
| POST | `/api/peer/share/stop` | Para o compartilhamento |
| POST | `/api/peer/receive` | `{"host", "port", "code", "folder"}` inicia a recepção |
| POST | `/api/peer/control` | `{"action": "pause"}` ou `{"action": "resume"}` |
| GET | `/api/peer/manifest?code=` | Usada pelo receptor |
| GET | `/api/peer/chunk?code=&index=&offset=` | Usada pelo receptor |
| POST | `/api/peer/quit` | Encerra este PeerShare (usada pela versão nova ao subir) |
| GET | `/api/peer/catalog` | Títulos que este console serve (sem código). `?all=1` vindo da LAN também lista os não aprovados, para propor |
| GET | `/api/peer/catalog/manifest?title=` | 202 enquanto calcula os hashes, depois o manifesto (`&all=1` da LAN: também de não aprovados) |
| GET | `/api/peer/catalog/chunk?title=&index=&offset=` | Usada pelo receptor |
| POST | `/api/peer/discover` | `{"hosts": [...]}` procura outros PS5 e lista o que dá para baixar |
| POST | `/api/peer/download` | `{"host", "port", "title"}` baixa e instala um título |

## Limites

- Experimental. A transferência não é criptografada: use apenas em rede local confiável.
- Só IPv4 na rede local. Não atravessa NAT nem CGNAT.
- Um compartilhamento manual e uma recepção por vez. O catálogo atende vários títulos ao mesmo tempo.
- O catálogo é aberto para qualquer aparelho da rede local, sem código.
- Patches e DLCs de pacotes instalados não acompanham o `app.pkg`.
- No envio manual, caminhos são digitados. Não há seletor de arquivos.
- Não há upload pelo navegador nem fila de jobs.

## Estrutura

- `source/backend/src/peer_transfer.cpp`, `peer_routes.cpp`: motor de transferência e rotas.
- `source/backend/src/path_guard.cpp`: regras de caminho extraídas do ProsperoMgr (caminhos do kernel recusados, verificação de espaço livre).
- `source/backend/src/file_jobs_stubs.cpp`: ganchos de upload e leitura que o servidor HTTP chama. Sempre reportam ocioso e recusam uploads, porque o PeerShare não registra rotas de upload.
- `source/backend/src/ui_page.cpp`: página única embutida no ELF.
- `source/backend/src/moderation.cpp`: verificação das listas assinadas (Ed25519, Monocypher em `source/third_party/`).
- `catalog/`: o catálogo moderado. `tools/moderator/peershare_mod.py`: propor, assinar e publicar.
- `tools/peer/peer.py`: cliente de linha de comando para Mac (compartilhar e receber).
- `tests/`: testes do motor nativo e do protocolo. `test_peer_transfer.sh` usa `/tmp` (mktemp).

## Licença

GPL-3.0-or-later ([LICENSE](LICENSE)). Créditos e licenças de terceiros em [NOTICE](NOTICE).
