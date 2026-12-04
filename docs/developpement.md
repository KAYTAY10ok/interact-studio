# Compiler et tester Interact Studio

La compilation utilise un compilateur C++17 et Qt 5.15. Sous macOS et Linux, le terminal intégré repose sur QTermWidget 5.

## macOS 15

Le build natif crée `Interact Studio.app`. Installez les outils de développement Apple et Qt 5.15. Avec Homebrew, utilisez les commandes suivantes depuis la racine du dépôt.

```sh
xcode-select --install
brew install cmake qt@5
qt_root="$(brew --prefix qt@5)"
bash tools/setup-macos.sh build/macos-deps "$qt_root"
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$qt_root;$PWD/build/macos-deps"
cmake --build build/macos --parallel 2
TMPDIR="$(cd "${TMPDIR:-/tmp}" && pwd -P)" ctest --test-dir build/macos --output-on-failure
open "build/macos/Interact Studio.app"
```

Sur Intel, le build GitHub utilise le kit Qt 5.15.2 `clang_64`. Vous pouvez définir `qt_root` sur votre propre installation Qt 5.15 pour l’architecture du Mac. Installez `ripgrep` si vous souhaitez tester l’ouverture rapide et la recherche de projet à partir du build de développement.

Pour produire le ZIP autonome, utilisez `bash tools/package-macos.sh build/macos build/macos-deps "$qt_root" dist`. Le script ajoute les bibliothèques, les ressources du terminal et `ripgrep`, puis vérifie les dépendances, les signatures et le démarrage de l’application.

## Linux

Sous Debian 12, installez les dépendances de compilation.

```sh
sudo apt install build-essential pkg-config qtbase5-dev libqtermwidget5-1-dev git ripgrep
make -j2
./build/interact-studio . src/main.cpp
```

Dans le Cloud Debian 13, lancez `./tools/cloud-setup.sh` avant `make` pour préparer les en-têtes et le terminal sans droits d’administration.

```sh
make -j2 check
make bench
```

Le benchmark hors écran mesure le traitement de 500 frappes dans un fichier C++ de 5 000 lignes. Comparez des builds optimisés sur la même machine, en relevant la médiane, le 95ᵉ percentile et la mémoire résidente au repos. Mesurez séparément les serveurs de langage utilisés dans le projet.

## Windows

Ouvrez un terminal **MSYS2 UCRT64** et installez les dépendances.

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt5-base,ripgrep}
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows --parallel 2
ctest --test-dir build/windows --output-on-failure
./build/windows/InteractStudio.exe
```

Installez aussi Git pour Windows. NSIS et `zip` sont requis pour recréer l’installateur et l’archive portable. [Préparer une release](publier.md)
