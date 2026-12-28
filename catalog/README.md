# Catálogo moderado

Só aparecem e só são aceitos nos consoles os títulos que um moderador aprovou: mesmo ID, mesmo tamanho e exatamente os mesmos arquivos (SHA-256 de cada um). Um jogo falso com o mesmo ID de um aprovado é recusado antes de qualquer byte ser gravado.

- `titles.json`: a lista proposta e aceita. Muda por pull request.
- `signed/<chave pública>.json`: a cópia da lista assinada por um moderador (Ed25519). **É isto que os consoles leem**, direto deste repositório, e só aceitam se a assinatura bater com uma das chaves embutidas no payload (`MODERATOR_KEYS` no `Makefile`).

Editar `titles.json` não muda nada nos consoles até um moderador assinar. O HTTPS do PS5 não confere certificados, então a assinatura é o que garante que a lista veio de um moderador, seja lá quem a entregou.

## Propor um título

Precisa de um PS5 com o PeerShare na mesma rede e do Python 3.

```sh
python3 tools/moderator/peershare_mod.py titles            # o que os consoles da rede oferecem
python3 tools/moderator/peershare_mod.py propose PPSA01234 # calcula a impressão digital e adiciona em titles.json
git checkout -b propor-PPSA01234 && git commit -am "catalog: propose PPSA01234" && gh pr create
```

O console calcula o SHA-256 de cada arquivo na primeira vez; títulos grandes levam alguns minutos.

## Moderar

1. Confira o jogo antes de aceitar o PR: que ele roda, que é o que diz ser e que a impressão digital (`content`) bate com a sua cópia (`propose` na sua máquina gera a mesma).
2. Depois do merge: `python3 tools/moderator/peershare_mod.py publish --push`. Assina `titles.json` como está no commit e grava `signed/<sua chave>.json`.
3. Os consoles pegam a lista nova na próxima busca ou em até 10 minutos.

Para tirar um título: `revoke PPSA01234`, commit e `publish --push`. A lista mais nova de cada moderador substitui a anterior, e uma lista antiga reenviada é recusada.

### Virar moderador

```sh
pip install cryptography
python3 tools/moderator/peershare_mod.py keygen SEU-APELIDO
```

A chave privada fica em `~/.config/peershare-moderator/` (modo 0600) e nunca vai para o repositório. Abra um PR adicionando a chave pública impressa em `MODERATOR_KEYS` no `Makefile`. Consoles passam a confiar nela a partir do build seguinte. Hoje basta a assinatura de um moderador para um título valer.
