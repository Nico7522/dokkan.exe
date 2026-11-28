# dokkan_loader

Fait tourner la version **Android ARM64** de *Dragon Ball Z Dokkan Battle* (6.7.0) sur **Windows x86-64**, jusqu'à l'écran titre, **hors ligne**.
Runs the **Android ARM64** build of *Dragon Ball Z Dokkan Battle* (6.7.0) on **Windows x86-64**, up to the title screen, **offline**.

## Démo / Demo

<p align="center">
  <img src="dokkanexe.png" alt="dokkan_loader.exe running the title screen on Windows" width="400">
</p>

*`dokkan_loader.exe` sur Windows : l'écran titre du jeu Android, rendu par le code ARM64 original émulé.*
*`dokkan_loader.exe` on Windows: the Android game's title screen, rendered by the original emulated ARM64 code.*

- [Français](#français)
- [English](#english)

> Usage personnel uniquement. Le code et les données du jeu appartiennent à Bandai Namco / Akatsuki ; ce dépôt ne les contient pas et ne doit pas être distribué avec eux.
> Personal use only. The game's code and data belong to Bandai Namco / Akatsuki; this repository does not contain them and must not be distributed with them.

---

# Français

## Utilisation rapide

**Prérequis :** Windows 10/11 x64, Visual Studio (C++), une carte graphique compatible OpenGL 3.0. Le premier build télécharge Unicorn et GLFW.

**Organisation attendue des dossiers :**
```
letsjuststartdokkanonwindows/
├── extrait_depuis_xapk/          APK extrait (lib/arm64-v8a/libcocos2dcpp.so, assets/)
└── Code/                         ce dépôt
    ├── files/                    (optionnel) copie de /data/data/<package>/files d'un téléphone
    └── sandbox/                  créé automatiquement : tout ce que le jeu écrit
```

**Compiler :**
```powershell
.\build.ps1
```

**Lancer :** double-clic sur `build\Release\dokkan_loader.exe`, ou :
```powershell
.\build\Release\dokkan_loader.exe
```
Patiente 1 à 2 minutes : le chargement est lent car tout est émulé. Clic gauche = toucher l'écran, Échap = touche retour Android. Le log est écrit dans `dokkan.log`.

**Options :**

| Option | Effet |
|---|---|
| `--height N` | hauteur de la fenêtre (format 9:16) |
| `--frames N` | s'arrête après N frames |
| `--screenshot F fichier.bmp` | capture d'écran à la frame F |
| `--tap F x y` | simule un toucher à la frame F |
| `--files dossier` / `--sandbox dossier` / `--assets dossier` / `--so fichier` | chemins alternatifs |

Variables d'environnement : `DOKKAN_TRACE=1` (trace chaque appel système), `DOKKAN_SLICE_MS` (tranche d'ordonnancement), `DOKKAN_ASYNC_PREEMPT=1` (préemption forcée, instable).

## Comment ça marche

### 1. Le problème de départ

Dokkan Battle n'est pas une application Windows. On dispose de :

- **`libcocos2dcpp.so`** (81 Mo) : tout le code du jeu, compilé pour un processeur **ARM64** (celui des téléphones). C'est une bibliothèque Linux/Android, pas un programme Windows.
- **Les assets** : images, sons, base de données, au format CRI (`.cpk`, `.acb`).
- **Du code Java** (dans l'APK) qui sert d'enveloppe : il crée la fenêtre Android et appelle le code natif.

Trois obstacles empêchent ce code de tourner sur un PC :

1. **Le processeur.** Un CPU de PC exécute des instructions x86-64 ; le jeu est écrit en instructions ARM64.
2. **Le système.** Le jeu appelle 456 fonctions d'Android (`malloc`, `fopen`, `pthread_create`, OpenGL ES, le son…) qui n'existent pas sous cette forme sur Windows.
3. **Java.** Le jeu s'attend à ce qu'une machine virtuelle Java tourne à côté et réponde à ses questions (langue, dossiers, préférences…).

Sans le code source, impossible de recompiler. Il fallait donc construire **un programme Windows qui imite un téléphone Android** juste assez pour que le vrai code du jeu croie y être.

### 2. L'architecture

```
┌──────────────────────────────── dokkan_loader.exe ────────────────────────────────┐
│                                                                                    │
│   Code ARM64 du jeu (libcocos2dcpp.so, original)                                   │
│        │  exécuté par                                                             │
│        ▼                                                                           │
│   Unicorn (émulateur CPU ARM64)  ◄── un CPU émulé par thread du jeu                │
│        │  quand le jeu appelle une fonction Android…                               │
│        ▼                                                                           │
│   Remplaçants écrits en C++ pour Windows :                                         │
│     libc (mémoire, fichiers, texte, temps) · pthreads · OpenGL ES → OpenGL         │
│     OpenSL ES → waveOut (son) · AAssetManager · fausse machine Java (JNI)          │
│                                                                                    │
└────────────────────────────────────────────────────────────────────────────────────┘
```

Le choix clé : **faire tourner le binaire original**, sans rien réécrire du jeu. Tout ce qui s'affiche est calculé par le vrai code du jeu.

### 3. Étape par étape

#### Étape 1 : comprendre le binaire (Ghidra)
Un jeu cocos2d-x démarre sur Android dans cet ordre :

1. `JNI_OnLoad` : Java charge la bibliothèque ;
2. `nativeSetContext` : Java donne le contexte de l'application ;
3. `nativeInit(largeur, hauteur)` : la surface OpenGL est prête, le jeu démarre (`AppDelegate`) ;
4. `nativeRender` : appelé à chaque image.

Le `.exe` reproduit cette séquence ([src/main.cpp](src/main.cpp)).

#### Étape 2 : charger le `.so` en mémoire ([src/elf_loader.cpp](src/elf_loader.cpp))
Sur Android, c'est le « linker » du système qui charge un `.so`. Le loader fait ce travail :
- copier les segments du fichier en mémoire ;
- appliquer les **711 530 relocations** (corriger les adresses internes selon l'endroit où le code est chargé) ;
- relier les **456 imports** : chaque fonction Android appelée par le jeu est branchée sur un petit « stub » qui renvoie vers du code Windows.

#### Étape 3 : l'émulateur et la mémoire partagée ([src/runtime.cpp](src/runtime.cpp))
**Unicorn**, un émulateur de CPU basé sur QEMU, lit les instructions ARM64 et les exécute sur x86.

L'astuce centrale : la mémoire du jeu est placée **à la même adresse** côté émulateur et côté Windows (2 Go réservés à `0x700000000000`). Un pointeur du jeu est donc directement utilisable par le code Windows, sans conversion. `strlen`, `memcpy` ou `glTexImage2D` passent tels quels au système.

Chaque import pointe vers deux instructions : `svc #n` puis `ret`. Quand le jeu appelle `fopen`, le CPU émulé déclenche l'interruption n. Le loader lit alors les arguments dans les registres ARM, exécute l'équivalent Windows, écrit le résultat dans `x0`, puis le jeu reprend.

#### Étape 4 : réécrire la libc Android ([src/libc_stubs.cpp](src/libc_stubs.cpp))
Environ 350 fonctions, par familles :
- **mémoire** : un allocateur dédié, car la mémoire doit rester dans la zone partagée ([src/heap.cpp](src/heap.cpp)) ;
- **texte et maths** : surtout des renvois vers Windows, avec des pièges :
  - `long` fait 64 bits sur Android et 32 sur Windows ;
  - `wchar_t` fait 4 octets d'un côté et 2 de l'autre ;
  - le `long double` ARM est un nombre 128 bits à convertir ;
- **printf/scanf** : réécrits entièrement ([src/gformat.cpp](src/gformat.cpp)), car le passage des arguments variables (`va_list`) sur ARM64 n'a rien à voir avec Windows ;
- **fichiers** : les chemins Android (`/data/data/com.bandainamcogames…`) sont redirigés vers des dossiers Windows ([src/vfs.cpp](src/vfs.cpp)). Les structures `stat`, `dirent` et `tm` sont reconstruites au format Android ;
- **réseau** : toutes les fonctions échouent volontairement, ce qui garantit **zéro appel serveur**.

Premier résultat : les **4 079 constructeurs** du jeu et `JNI_OnLoad` s'exécutent sans erreur.

#### Étape 5 : une fausse machine Java ([src/jni.cpp](src/jni.cpp), [src/java_bridge.cpp](src/java_bridge.cpp))
Le jeu pose constamment des questions à Java. Le loader fournit les deux tables de fonctions attendues (`JavaVM`, 8 entrées, et `JNIEnv`, 233 entrées), plus un mini-modèle d'objets : classes, chaînes, tableaux.

Chaque appel Java inconnu est **journalisé** (`[java?] …`) et renvoie 0 ou null. Les réponses nécessaires ont ensuite été ajoutées au cas par cas en lisant le log :
- les chemins de cocos2d-x et la langue ;
- `SharedPreferences`, sauvegardées dans `sandbox/` ;
- le `ClassLoader` ;
- la version de l'appli ;
- la permission des notifications.

#### Étape 6 : la fenêtre et le rendu ([src/gles.cpp](src/gles.cpp), [src/platform.cpp](src/platform.cpp))
- La fenêtre est créée avec **GLFW**.
- Le jeu parle **OpenGL ES 2.0** (mobile) ; le PC parle **OpenGL**. Les ~95 fonctions sont traduites une par une. Grâce à la mémoire partagée, textures et sommets partent directement au driver.
- Les **shaders** GLSL ES sont réécrits à la volée en GLSL desktop (`precision` retiré, `#version 120` ajouté…).
- Le jeu reçoit une liste d'extensions OpenGL ES factice, pour qu'il pense tourner sur un GPU mobile.

#### Étape 7 : les threads ([src/threads.cpp](src/threads.cpp))
Le middleware **CRI** (lecture des `.cpk`, son) exige des threads ; le jeu en crée une quinzaine.

- Chaque thread du jeu a **son propre CPU émulé** (un moteur Unicorn) et son propre thread Windows, avec la mémoire partagée.
- Un **verrou global équitable** garantit qu'un seul thread émulé avance à la fois, ce qui rend les instructions atomiques ARM correctes.
- Mutex, variables de condition, rwlocks, `pthread_once` et `futex` sont réimplémentés. Un thread qui attend libère le verrou.

**Le bug le plus difficile :** au début, un chien de garde interrompait de force le thread en cours toutes les 3 ms (`uc_emu_stop`). Résultat : des plantages **différents à chaque lancement** (palette PNG nulle, contexte OpenSSL corrompu, saut vers des octets d'instructions…).

Pour isoler la cause :
1. **Dépassement de pile ?** Piles agrandies à 8 Mo : le crash se déplace, sans disparaître.
2. **Allocateur ?** Détection des doubles libérations : rien.
3. **Préemption forcée avec un seul thread ?** Aucun problème.
4. **Ordonnancement coopératif sans interruption forcée ?** Plus de crash, mais le jeu se bloque.

Conclusion : l'interruption forcée avec plusieurs moteurs Unicorn corrompt l'état. Solution : un **ordonnancement coopératif**, où les threads se passent la main quand ils appellent une fonction système. Pour la seule boucle d'attente du jeu qui n'en appelle aucune (interrogation d'un statut CRI), un **point de passage** a été inséré : la première instruction de la fonction est remplacée par un saut vers un trampoline qui cède la main, rejoue l'instruction d'origine, puis revient.

#### Étape 8 : le son ([src/sles.cpp](src/sles.cpp))
CRI sort le son via **OpenSL ES**, l'API audio d'Android. Elle est émulée (moteur, mixeur, lecteurs à file de buffers). Un thread audio envoie les buffers PCM à **waveOut** (Windows) et prévient CRI quand chacun a été joué.

#### Étape 9 : les patchs du jeu
Quelques fonctions qui supposent des services en ligne sont neutralisées par un `ret` à leur début (adresses Ghidra) :
- **`0x344ec04`**, l'initialisation Firebase du jeu : sans `google-services.json`, l'objet Firebase est nul et le jeu plantait ;
- **`0x46f1fdc`**, `firebase::analytics::Initialize` ;
- **`0x46f3584`**, `LogAssert` de Firebase : les appels analytics deviennent des opérations vides au lieu d'un `abort()`.

Ces endroits ont été trouvés grâce à la **pile d'appels** affichée à chaque plantage (chaîne des frame pointers ARM64), puis Ghidra et `llvm-objdump`.

#### Étape 10 : les données
- Avec seulement l'APK, le jeu ne trouve pas sa base : copier la petite base de l'APK mène à l'écran « Now Loading… ».
- Le **dossier `files`** d'un téléphone (13 Go : vraie base de 106 Mo et assets téléchargés) débloque tout. Il est branché en **couche lecture seule** : le jeu lit ces fichiers, et tout ce qu'il écrit va dans `sandbox/` (copie à l'écriture). L'original n'est jamais modifié.
- Les `.cpk` n'ont pas besoin d'être extraits : c'est le CRI du jeu qui les lit.

Résultat : chargement, écran d'avertissement, tap, puis **écran titre**. Le `GET /ping` vers le serveur échoue silencieusement.

#### Étape 11 : les finitions
- **Double-clic** : le `.exe` retrouve son dossier tout seul, et les erreurs s'affichent dans une boîte de dialogue.
- **Fenêtre réactive** : une frame de chargement dure ~35 s ; la fenêtre continue de traiter ses messages pour ne pas être marquée « Ne répond pas ».
- **Log** dans `dokkan.log`, options `--screenshot` et `--tap`.
- **Icône** du jeu intégrée au `.exe` ([res/app.rc](res/app.rc)).

### 4. Les outils de diagnostic
- **`[UNIMPL]`** : fonctions Android appelées mais pas encore écrites.
- **`[java?]`** : questions posées à Java restées sans réponse.
- **`[CRASH]` et `[HOST CRASH]`** : registres et pile d'appels du jeu, avec les adresses Ghidra.
- **`[spin]`** : thread qui monopolise le CPU sans céder la main.
- **Captures d'écran automatiques** pour « voir » le jeu sans être devant.

### 5. Limites
- **Lent** au chargement : tout le code ARM est émulé, le déchiffrement de la base prend ~35 s.
- **Ordonnancement coopératif** : une autre boucle d'attente « muette » pourrait bloquer le jeu. Il faudrait alors ajouter un point de passage (une ligne dans `src/main.cpp`).
- **Hors ligne par conception** : pas de progression au-delà de l'écran titre sans serveur.
- **Usage personnel** uniquement.

---

# English

## Quick start

**Requirements:** Windows 10/11 x64, Visual Studio (C++), a graphics card with OpenGL 3.0. The first build downloads Unicorn and GLFW.

**Expected folder layout:**
```
letsjuststartdokkanonwindows/
├── extrait_depuis_xapk/          extracted APK (lib/arm64-v8a/libcocos2dcpp.so, assets/)
└── Code/                         this repository
    ├── files/                    (optional) copy of a phone's /data/data/<package>/files
    └── sandbox/                  created automatically: everything the game writes
```

**Build:**
```powershell
.\build.ps1
```

**Run:** double-click `build\Release\dokkan_loader.exe`, or:
```powershell
.\build\Release\dokkan_loader.exe
```
Wait 1 to 2 minutes: loading is slow because everything is emulated. Left click = touch the screen, Esc = Android back key. The log is written to `dokkan.log`.

**Options:**

| Option | Effect |
|---|---|
| `--height N` | window height (9:16 aspect ratio) |
| `--frames N` | stop after N frames |
| `--screenshot F file.bmp` | screenshot at frame F |
| `--tap F x y` | simulate a touch at frame F |
| `--files dir` / `--sandbox dir` / `--assets dir` / `--so file` | alternative paths |

Environment variables: `DOKKAN_TRACE=1` (trace every system call), `DOKKAN_SLICE_MS` (scheduling slice), `DOKKAN_ASYNC_PREEMPT=1` (forced preemption, unstable).

## How it works

### 1. The starting problem

Dokkan Battle is not a Windows application. What we have:

- **`libcocos2dcpp.so`** (81 MB): all the game's code, compiled for an **ARM64** processor (the kind phones use). It's a Linux/Android library, not a Windows program.
- **The assets**: images, sounds, database, in CRI format (`.cpk`, `.acb`).
- **Java code** (in the APK) acting as a wrapper: it creates the Android window and calls the native code.

Three obstacles stop that code from running on a PC:

1. **The processor.** A PC CPU executes x86-64 instructions; the game is written in ARM64 instructions.
2. **The system.** The game calls 456 Android functions (`malloc`, `fopen`, `pthread_create`, OpenGL ES, audio…) that don't exist in that form on Windows.
3. **Java.** The game expects a Java virtual machine to run alongside it and answer its questions (language, folders, preferences…).

Without the source code, recompiling is impossible. So the plan was to build **a Windows program that imitates an Android phone** well enough for the real game code to believe it's running on one.

### 2. The architecture

```
┌──────────────────────────────── dokkan_loader.exe ────────────────────────────────┐
│                                                                                    │
│   The game's ARM64 code (libcocos2dcpp.so, original)                               │
│        │  executed by                                                             │
│        ▼                                                                           │
│   Unicorn (ARM64 CPU emulator)  ◄── one emulated CPU per game thread               │
│        │  when the game calls an Android function…                                │
│        ▼                                                                           │
│   Replacements written in C++ for Windows:                                         │
│     libc (memory, files, text, time) · pthreads · OpenGL ES → OpenGL               │
│     OpenSL ES → waveOut (audio) · AAssetManager · fake Java VM (JNI)               │
│                                                                                    │
└────────────────────────────────────────────────────────────────────────────────────┘
```

The key decision: **run the original binary**, without rewriting any of the game. Everything on screen is computed by the real game code.

### 3. Step by step

#### Step 1: understanding the binary (Ghidra)
On Android, a cocos2d-x game starts in this order:

1. `JNI_OnLoad`: Java loads the library;
2. `nativeSetContext`: Java hands over the application context;
3. `nativeInit(width, height)`: the OpenGL surface is ready and the game starts (`AppDelegate`);
4. `nativeRender`: called every frame.

The `.exe` reproduces this sequence ([src/main.cpp](src/main.cpp)).

#### Step 2: loading the `.so` into memory ([src/elf_loader.cpp](src/elf_loader.cpp))
On Android, the system "linker" loads a `.so`. The loader does that job:
- copy the file's segments into memory;
- apply the **711,530 relocations** (fix up internal addresses for wherever the code is loaded);
- link the **456 imports**: every Android function the game calls is wired to a small "stub" that forwards to Windows code.

#### Step 3: the emulator and shared memory ([src/runtime.cpp](src/runtime.cpp))
**Unicorn**, a QEMU-based CPU emulator, reads ARM64 instructions and executes them on x86.

The central trick: the game's memory sits at **the same address** on the emulator side and the Windows side (2 GB reserved at `0x700000000000`). A game pointer can therefore be used directly by Windows code, with no conversion. `strlen`, `memcpy` or `glTexImage2D` go straight to the system.

Each import points to two instructions: `svc #n` followed by `ret`. When the game calls `fopen`, the emulated CPU raises interrupt n. The loader then reads the arguments from the ARM registers, runs the Windows equivalent, writes the result into `x0`, and the game carries on.

#### Step 4: rewriting Android's libc ([src/libc_stubs.cpp](src/libc_stubs.cpp))
About 350 functions, by family:
- **memory**: a dedicated allocator, because memory has to stay inside the shared area ([src/heap.cpp](src/heap.cpp));
- **text and math**: mostly forwards to Windows, with a few traps:
  - `long` is 64-bit on Android and 32-bit on Windows;
  - `wchar_t` is 4 bytes on one side and 2 on the other;
  - ARM's `long double` is a 128-bit number that needs converting;
- **printf/scanf**: rewritten from scratch ([src/gformat.cpp](src/gformat.cpp)), because ARM64's variadic-argument passing (`va_list`) is nothing like Windows';
- **files**: Android paths (`/data/data/com.bandainamcogames…`) are redirected to Windows folders ([src/vfs.cpp](src/vfs.cpp)). The `stat`, `dirent` and `tm` structures are rebuilt in Android's format;
- **network**: every function deliberately fails, which guarantees **zero server calls**.

First result: the game's **4,079 constructors** and `JNI_OnLoad` run without errors.

#### Step 5: a fake Java VM ([src/jni.cpp](src/jni.cpp), [src/java_bridge.cpp](src/java_bridge.cpp))
The game constantly asks Java questions. The loader provides the two function tables it expects (`JavaVM`, 8 entries, and `JNIEnv`, 233 entries), plus a small object model: classes, strings, arrays.

Every unknown Java call is **logged** (`[java?] …`) and returns 0 or null. The answers that were needed were then added case by case by reading the log:
- cocos2d-x paths and the language;
- `SharedPreferences`, saved in `sandbox/`;
- the `ClassLoader`;
- the app version;
- the notification permission.

#### Step 6: the window and rendering ([src/gles.cpp](src/gles.cpp), [src/platform.cpp](src/platform.cpp))
- The window is created with **GLFW**.
- The game speaks **OpenGL ES 2.0** (mobile); the PC speaks **OpenGL**. The ~95 functions are translated one by one. Thanks to the shared memory, textures and vertices go straight to the driver.
- **GLSL ES shaders** are rewritten on the fly into desktop GLSL (`precision` removed, `#version 120` added…).
- The game gets a fake OpenGL ES extensions list, so it thinks it's running on a mobile GPU.

#### Step 7: threads ([src/threads.cpp](src/threads.cpp))
The **CRI** middleware (`.cpk` reading, audio) requires threads; the game creates about fifteen.

- Each game thread gets **its own emulated CPU** (a Unicorn engine) and its own Windows thread, with the shared memory.
- A **fair global lock** ensures only one emulated thread runs at a time, which keeps ARM atomic instructions correct.
- Mutexes, condition variables, rwlocks, `pthread_once` and `futex` are reimplemented. A waiting thread releases the lock.

**The hardest bug:** at first, a watchdog forcibly interrupted the running thread every 3 ms (`uc_emu_stop`). Result: **different crashes on every run** (null PNG palette, corrupted OpenSSL context, jumps into instruction bytes…).

To isolate the cause:
1. **Stack overflow?** Stacks enlarged to 8 MB: the crash moves but doesn't go away.
2. **The allocator?** Double-free detection: nothing.
3. **Forced preemption with a single thread?** No problem at all.
4. **Cooperative scheduling without forced interrupts?** No more crashes, but the game hangs.

Conclusion: forced interruption with several Unicorn engines corrupts the state. Solution: **cooperative scheduling**, where threads hand over control whenever they call a system function. For the one game wait loop that calls none (polling a CRI status), a **handover point** was inserted: the function's first instruction is replaced by a jump to a trampoline that yields, replays the original instruction, then jumps back.

#### Step 8: audio ([src/sles.cpp](src/sles.cpp))
CRI outputs sound through **OpenSL ES**, Android's audio API. It is emulated (engine, mixer, buffer-queue players). An audio thread sends the PCM buffers to **waveOut** (Windows) and tells CRI when each one has finished playing.

#### Step 9: patching the game
A few functions that assume online services are disabled with a `ret` at their start (Ghidra addresses):
- **`0x344ec04`**, the game's Firebase initialization: without `google-services.json`, the Firebase object is null and the game crashed;
- **`0x46f1fdc`**, `firebase::analytics::Initialize`;
- **`0x46f3584`**, Firebase's `LogAssert`: analytics calls become no-ops instead of an `abort()`.

These places were found thanks to the **call stack** printed on every crash (ARM64 frame-pointer chain), then Ghidra and `llvm-objdump`.

#### Step 10: the data
- With the APK alone, the game can't find its database: copying the APK's small database gets you to the "Now Loading…" screen.
- A phone's **`files` folder** (13 GB: the real 106 MB database and the downloaded assets) unlocks everything. It is plugged in as a **read-only layer**: the game reads those files, and everything it writes goes into `sandbox/` (copy-on-write). The original is never modified.
- The `.cpk` files don't need extracting: the game's own CRI reads them.

Result: loading, warning screen, tap, then **the title screen**. The `GET /ping` to the server fails silently.

#### Step 11: finishing touches
- **Double-click**: the `.exe` finds its folder on its own, and errors show up in a dialog box.
- **Responsive window**: a loading frame takes ~35 s; the window keeps processing its messages so it isn't marked "Not responding".
- **Log** in `dokkan.log`, `--screenshot` and `--tap` options.
- **Game icon** embedded in the `.exe` ([res/app.rc](res/app.rc)).

### 4. Diagnostic tools
- **`[UNIMPL]`**: Android functions called but not written yet.
- **`[java?]`**: questions asked to Java that got no answer.
- **`[CRASH]` and `[HOST CRASH]`**: the game's registers and call stack, with Ghidra addresses.
- **`[spin]`**: a thread hogging the CPU without yielding.
- **Automatic screenshots** to "see" the game without sitting in front of it.

### 5. Limits
- **Slow** while loading: all ARM code is emulated, and decrypting the database takes ~35 s.
- **Cooperative scheduling**: another "silent" wait loop could hang the game. It would then need a handover point (one line in `src/main.cpp`).
- **Offline by design**: no progress past the title screen without a server.
- **Personal use** only.
