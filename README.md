# Light Host 2

Легкий хост для VST3/LV2-плагінів для **Windows** і **Linux**. Він пропускає звук із вхідного аудіопристрою через ланцюжок ефектів і віддає на вихід. Програма живе в треї, а керувати нею можна з невеликого вікна.

![Light Host 2](docs/screenshot.png)

## Що змінилося порівняно з 1.x

- **JUCE 8 + CMake** замість JUCE 4 і Projucer (`.jucer`). JUCE завантажується автоматично під час першої збірки.
- **Нове аудіоядро.** Замість `AudioProcessorGraph`, який перебудовувався при кожній зміні, тепер простий послідовний ланцюжок. Bypass і зміна порядку **не пересоздають плагіни**, тож звук не обривається і не клацає.
- **Новий інтерфейс:** темна тема, шрифт Inter, картки плагінів, порядок можна змінювати перетягуванням, є рівнеміри IN/OUT і показ затримки.
- Якщо плагін не знайдено (наприклад, його видалили), він залишається в ланцюжку з позначкою «Not available», і його налаштування не губляться.
- Виправлено помилки 1.x: нескінченний цикл під час видалення, падіння, коли плагін не завантажився, і збереження стану не в той плагін.
- Стан плагінів автоматично зберігається щохвилини й при виході.

> Налаштування версії 1.x не переносяться. Після першого запуску треба заново просканувати плагіни (кнопка **Plugins**).

## Підтримувані формати

| | Windows | Linux |
|---|---|---|
| VST3 | ✅ | ✅ |
| LV2 | — | ✅ |
| VST2 | опційно* | опційно* |
| Аудіо | ASIO, WASAPI, DirectSound | ALSA, JACK |

\* VST2 потребує VST2 SDK (див. нижче). ASIO у збірках з GitHub Actions уже ввімкнений: SDK завантажується автоматично. Під час локальної збірки без ASIO SDK програма теж працює, але без драйверів ASIO.

---

## Збірка на Windows

### 1. Що встановити (один раз)

1. **Visual Studio 2022 або новішу** (підійде безкоштовна Community): https://visualstudio.microsoft.com/
   В інсталяторі поставте галочку **«Desktop development with C++»** («Розробка класичних застосунків на C++»).
2. **CMake 3.22+**: https://cmake.org/download/ (Windows x64 Installer). Під час встановлення виберіть *«Add CMake to the system PATH»*.
   Якщо у вас Visual Studio 2026, потрібен CMake 4.2 або новіший.
3. **Git**: https://git-scm.com/download/win. Він потрібен, щоб CMake завантажив JUCE.

Перевірте у новому вікні `cmd`:

```bat
cmake --version
git --version
```

### 2. Зібрати

Розпакуйте архів, наприклад у `C:\dev\LightHost`, і запустіть:

```bat
cd C:\dev\LightHost
build-windows.bat
```

Перша збірка триває 5–15 хвилин: завантажується JUCE (~150 МБ) і компілюється. Наступні збірки значно швидші.

Готова програма: `build\LightHost_artefacts\Release\LightHost.exe`.
Це один `.exe`, який не потребує встановлення чи Visual C++ Redistributable. Його можна скопіювати куди завгодно.

### 3. (Опційно) ASIO та VST2 під час локальної збірки

**ASIO** дає найменшу затримку зі звуковими картами, які мають свій ASIO-драйвер.
1. Завантажте ASIO SDK: https://www.steinberg.net/developers/ (розділ *ASIO SDK*) і розпакуйте, наприклад, у `C:\sdk\asiosdk`. Усередині має бути `common\iasiodrv.h`.
2. Перезберіть:
   ```bat
   set ASIO_SDK=C:\sdk\asiosdk
   build-windows.bat
   ```

**VST2.** Steinberg більше не роздає VST2 SDK. Якщо він у вас є (тека, у якій лежить `pluginterfaces\vst2.x\aeffect.h`), то:
```bat
set VST2_SDK=C:\sdk\vst2sdk
build-windows.bat
```

Якщо ці SDK вже вказали, а потім хочете вимкнути, видаліть теку `build` і зберіть заново.

### Збірка у Visual Studio (альтернатива)

`File → Open → Folder…` → виберіть теку проєкту. Visual Studio сама підхопить `CMakeLists.txt`. Виберіть конфігурацію `x64-Release` і натисніть **Build → Build All**.

### Якщо щось не так

- **`CMake not found` / `Git not found`.** Програма не додана в PATH: перевстановіть її з відповідною галочкою або перезапустіть `cmd`.
- **`No CMAKE_CXX_COMPILER could be found` / `could not find any instance of Visual Studio`.** Не встановлено компонент «Desktop development with C++» або версія CMake застара для вашої Visual Studio.
- **Помилка завантаження JUCE.** Перевірте інтернет або проксі. Можна завантажити JUCE 8.0.10 вручну (`git clone --branch 8.0.10 https://github.com/juce-framework/JUCE.git C:\sdk\JUCE`) і зібрати так:
  `cmake -S . -B build -A x64 -DLIGHTHOST_JUCE_DIR=C:\sdk\JUCE`, а потім `cmake --build build --config Release`.

---

## Збірка на Linux

```bash
./build-linux.sh
```

Скрипт ставить залежності через `apt` (Debian/Ubuntu), а потім збирає програму. Для інших дистрибутивів встановіть аналоги пакетів зі скрипта і запустіть його з `SKIP_DEPS=1 ./build-linux.sh`.

Готова програма: `build/LightHost_artefacts/Release/LightHost`.

## Користування

1. **Plugins → Scan** сканує стандартні теки плагінів (на Windows це `C:\Program Files\Common Files\VST3`).
2. **⚙ (Settings)** — виберіть тип пристрою (на Windows для найменшої затримки вибирайте **ASIO**) та вхідний і вихідний пристрої, частоту дискретизації та розмір буфера. Що менший буфер, то менша затримка (на Windows для цього найкраще підходять WASAPI exclusive або ASIO).
3. **Add plugin** додає ефект у кінець ланцюжка.
4. На картці плагіна: ⏻ вмикає чи вимикає bypass, ☰ відкриває вікно плагіна, ✕ видаляє його. Порядок можна змінювати перетягуванням, а правий клік відкриває меню.
5. Кнопка ⏻ угорі вмикає або вимикає весь ланцюжок.

**Трей:** лівий клік показує або ховає вікно. Правий клік відкриває меню з bypass, швидким увімкненням і вимкненням окремих плагінів і виходом.
У налаштуваннях є параметр «Keep running in the tray when the window is closed». На Windows він увімкнений за замовчуванням, а на Linux вимкнений, бо не на кожному робочому столі є трей.

**Параметри запуску:**
- `--minimized` — запустити одразу в треї.
- `--multi-instance=NAME` — окремий екземпляр зі своїми налаштуваннями (наприклад, для другої звукової карти).

**Де зберігаються налаштування:** `%APPDATA%\LightHost\` на Windows і `~/.config/LightHost/` на Linux.

## Структура коду

| Файл | Що робить |
|---|---|
| `Source/AudioEngine.*` | Аудіопристрій, ланцюжок плагінів, збереження і завантаження стану |
| `Source/MainComponent.*` | Головне вікно: картки, рівнеміри, меню, налаштування |
| `Source/PluginWindow.*` | Вікна редакторів плагінів |
| `Source/Theme.*` | Тема оформлення, іконки, шрифти |
| `Source/Main.cpp` | Застосунок, вікно, трей |
| `.github/workflows/build.yml` | Автоматична збірка для Windows і Linux на GitHub Actions |

## Ліцензії

- Light Host: GPLv2+ (див. `license`, `gpl.txt`). Оригінальний автор — Rolando Islas.
- JUCE: AGPLv3 / комерційна ліцензія — https://juce.com
- VST3 SDK: MIT (з JUCE 8)
- Шрифт Inter: SIL Open Font License (`Resources/fonts/Inter-OFL.txt`)
