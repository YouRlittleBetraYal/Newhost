# Light Host 2: інструкція для Claude

Хост VST3/LV2-плагінів на JUCE 8.0.10 (C++17, CMake) для Windows і Linux. Звук іде так: вхід звукової карти → ланцюжок плагінів на кожен вхід → довільна кількість виходів (звукова карта або віртуальний кабель на другому пристрої). Усе в `Source/` (плоско, 23 файли). Описи для користувача: `README.md`. Деталі устрою: `docs/ARCHITECTURE.md`, `docs/AUDIO_ENGINE.md`, `docs/PLUGIN_SYSTEM.md`.

## Правила роботи для Claude

1. Перед завданням визнач мінімальний набір файлів за таблицею «Де що шукати» нижче й читай тільки його.
2. Не скануй весь проєкт, якщо завдання стосується однієї підсистеми. Каталог плоский, тому достатньо `Grep` за іменем методу.
3. Не читай `build/`, `.git/`, `_deps/` та код JUCE без прямої потреби. Поведінку JUCE перевіряй у документації, а не в його вихідниках.
4. Не перечитуй файли, чия архітектура не змінилась. Якщо цей файл і `docs/` вже описують те, що тобі треба, віри їм і читай лише тіло потрібної функції (див. таблицю: файл + функція).
5. Не переписуй файл цілком заради дрібної правки. Роби цільові `Edit`.
6. Вноси мінімальні зміни: без побічного рефакторингу, перейменувань і «заодно».
7. Перед зміною публічного інтерфейсу (`AudioEngine.h`, `EngineTypes.h`, `LevelMeter.h`, `PluginWindow.h`, фабрики в `SettingsView.h`) знайди всі виклики через `Grep` і вкажи, що довелося змінити.
8. Якщо змінюєш поведінку, що описана в `docs/`, оновлюй відповідний документ у тому ж коміті. Не дублюй одну інформацію у двох документах.

## Структура

```
CMakeLists.txt        збірка (JUCE через FetchContent, перелік .cpp вручну)
build-linux.sh        збірка на Linux (apt + Ninja), build-windows.bat для Windows
.github/workflows/    CI: windows (з ASIO SDK) і linux
Source/               весь код програми
Resources/            іконка, шрифт Inter (вбудовується через juce_add_binary_data)
docs/                 документація і скріншот
tests/                автоматичні тести, тестові плагіни, бенчмарк (див. tests/README.md)
build/                результат збірки (у .gitignore, не читати)
```

## Файли в Source/

| Файл | Призначення |
|---|---|
| `Main.cpp` | Застосунок: налаштування (`PropertiesFile`), створення рушія і вікна, трей, `--multi-instance=NAME`, `--minimized` |
| `AudioEngine.h` | Клас рушія: увесь публічний API і приватний стан |
| `EngineTypes.h` | `PluginSlot`, `OutputRoute`, `RoutingMode`, `PerfCounter`, `EngineStats`, `dbToGain`, `ioChannels` |
| `AudioEngine.cpp` | Конструктор/деструктор, пристрої та їхнє відновлення, таймери, діагностика (`updateStats`) |
| `EngineChains.cpp` | Плагіни й ланцюжки, режим стерео/окремі входи, смуги входів (gain/mute), затримка ланцюжка |
| `EngineRoutes.cpp` | Виходи: створення, джерела L/R, гучність, затримка virtual cable |
| `EngineState.cpp` | Збереження й завантаження стану, пресети, XML ланцюжків і виходів |
| `EngineProcess.cpp` | Аудіо-колбек і вся обробка сигналу (код реального часу) |
| `OutputBridge.h` | Міст до другого пристрою: FIFO + підстроювання частоти (header-only) |
| `MainComponent.*` | Головне вікно, меню, діалоги, меню пресетів, мост UI ↔ рушій |
| `ChainView.*` | Колонки ланцюжків (`ChainColumn`, `ColumnsHolder`); картки плагінів `SlotCard` лише в `.cpp` |
| `OutputsView.*` | Панель виходів (`OutputsPanel`); рядок `OutputRow` лише в `.cpp` |
| `SettingsView.*` | Налаштування і вікно бібліотеки плагінів; назовні тільки дві фабрики |
| `PluginWindow.*` | Вікна редакторів плагінів (`PluginWindowManager`) |
| `LevelMeter.*` | Індикатор рівня і `formatDb()` |
| `Theme.*` | Кольори, шрифт, іконки, `LookAndFeel` |

## Зв'язки

`Main` → `AudioEngine` + `MainComponent`. `MainComponent` володіє `ChainView`, `OutputsView`, вікнами налаштувань і редакторів. UI викликає лише публічний API рушія. Рушій повідомляє UI через `ChangeBroadcaster` (перебудова) і колбеки `hasOpenEditors`, `onSlotWillBeRemoved`. Рівні UI бере сам кожні 1/30 с (`takeInputPeak`, `takeOutputPeak`, `takeRoutePeak`). Рушій нічого не знає про UI. Повна схема: `docs/ARCHITECTURE.md`.

## Де що шукати

| Задача | Де |
|---|---|
| Обробка сигналу, порядок кроків у блоці | `EngineProcess.cpp`: `processChunk`, `runChain` |
| Маршрутизація входів → виходи, джерела L/R, Mix | `processChunk` (крок 2), `OutputRoute` у `EngineTypes.h`, `EngineRoutes.cpp` |
| Gain/mute входу, плавна зміна | `EngineChains.cpp`: `setInputGainDb`; `EngineProcess.cpp`: `rampGain` |
| Додати, видалити, перемістити, bypass плагіна | `EngineChains.cpp`: `addPlugin`, `removePlugin`, `movePlugin`, `setBypassed` |
| Розкладка каналів плагіна (моно/стерео) | `EngineChains.cpp`: `applyChannelLayout`, `reconfigureAllPlugins`, `PluginSlot::refreshChannelInfo` |
| Перемикання «Stereo / Separate inputs» | `EngineChains.cpp`: `setRoutingMode` |
| Віртуальний кабель, дрейф годинників, FIFO | `OutputBridge.h`, `EngineRoutes.cpp`: `createRoute`, `setCableLatencyMode`, `getRouteLatencyMs` |
| Вибір, відновлення, перезапуск пристроїв | `AudioEngine.cpp`: `recoverDevices`, `restartAudio`, `changeListenerCallback` |
| Збереження налаштувань і ланцюжків | `EngineState.cpp`: `saveState`, `loadState`, `createChainXml`, `loadChain` |
| Пресети | `EngineState.cpp`: `savePreset`, `loadPreset`, `getPresetsFolder` |
| Вимірювання продуктивності | `AudioEngine.cpp`: `updateStats`; `PerfCounter`, `EngineStats` у `EngineTypes.h` |
| Сканування плагінів | `SettingsView.cpp`: `PluginManagerWindow` (`PluginListComponent`) |
| Меню «додати плагін» | `MainComponent.cpp`: `showAddPluginMenu` |
| Редактор плагіна | `PluginWindow.cpp` |
| Вигляд колонки / картки плагіна | `ChainView.cpp` |
| Вигляд виходу | `OutputsView.cpp` |
| Меню пресетів, діалог пристрою виходу | `MainComponent.cpp`: `showPresetsMenu`, `showRouteDeviceDialog` |
| Трей, закриття у трей, запуск зі згорнутим вікном | `Main.cpp` |
| Кольори, іконки, стиль віджетів | `Theme.*` |

## Точки входу в рушій

- **Створення:** `Main.cpp`, `LightHostApplication::initialise` → `AudioEngine (settings)`.
- **Аудіопотік головного пристрою:** `AudioEngine::audioDeviceIOCallbackWithContext` (`EngineProcess.cpp`) → `processChunk` → `runChain`. Реєстрація: `deviceManager.addAudioCallback (this)` у конструкторі.
- **Аудіопотік другого пристрою:** `OutputBridge::audioDeviceIOCallbackWithContext` (споживач FIFO). Виробник: `OutputBridge::push`, його викликає `processChunk`.
- **Повідомлення потоку:** публічні методи `AudioEngine` (тільки з потоку повідомлень), `changeListenerCallback`, `timerCallback` (автозбереження 60 с), `recoveryTimer` (2 с, `recoverDevices`), `statsTimer` (1 с, `updateStats`).

## JUCE і VST3

- Заголовок JUCE один: `#include <JuceHeader.h>`. У `.cpp` пишемо `using namespace juce;`, у заголовках використовуємо `juce::`.
- Публічні методи `AudioEngine` викликаються тільки з потоку повідомлень (так і задокументовано в `AudioEngine.h`).
- Нові плагіни створюються асинхронно (`createPluginInstanceAsync`), при завантаженні збереженого стану синхронно (`createPluginInstance` у `loadChain`).
- Перед зміною розкладки каналів або `prepareToPlay` плагін призупиняють: `suspendProcessing (true)` ... `suspendProcessing (false)` (`reconfigureAllPlugins`).
- Перед знищенням слота закривають його редактор (`onSlotWillBeRemoved`). Слот, який видалили, руйнується в `publishChains` на потоці повідомлень.
- Не фільтруй плагіни за кількістю каналів: сканування VST3 часто повертає 0 (див. коментар у `showAddPluginMenu`).
- Плагін, який не завантажився, лишається в ланцюжку зі збереженим станом (`PluginSlot::pendingState`). Не видаляй його мовчки.
- Формати плагінів задають макроси в `CMakeLists.txt`: VST3 завжди, VST2 лише з `LIGHTHOST_VST2_SDK`, LV2 на Linux, AU на macOS.

## Реальний час (аудіопотік)

Аудіопотік це `audioDeviceIOCallbackWithContext`, `processChunk`, `runChain`, `chainHasWork`, `rampGain`, `peakOfBlock`, `updatePeak`, `OutputBridge::push` і колбек мосту. У них заборонено:

- виділяти пам'ять (`new`, зміна розміру `std::vector`, `String`, `AudioBuffer::setSize`, створення `std::function`), логувати, працювати з файлами;
- чекати на замок. Тут лише `SpinLock::ScopedTryLockType`, при промаху блок пропускається і рахується в `lockMissCount`;
- питати плагін про розкладку каналів: використовуй `slot->cachedChannels`, `cachedMonoOut`;
- звертатися до UI або `PropertiesFile`.

Спільні дані: атомарні поля, або «подвійний вигляд» (`slots` для потоку повідомлень, `audioSlots` для аудіо), що міняється під замком за вказівник; виділення пам'яті та знищення об'єктів поза замком на потоці повідомлень. Порядок замків: `routeLock`, потім `chainLock`. Допоміжні функції реального часу тримай у `EngineProcess.cpp`, щоб компілятор їх інлайнив. Деталі: `docs/AUDIO_ENGINE.md`.

## CMake

- Новий `.cpp` додавай у `target_sources` у `CMakeLists.txt` вручну (glob не використовується). Заголовки не перелічуються.
- Структуру `Source/` лишай плоскою (`target_include_directories (... Source)`).
- Нові `JUCE_*` визначення додавай у `target_compile_definitions`. Новий модуль JUCE у `target_link_libraries` (зараз: `juce_audio_utils`, `juce_audio_processors`, `juce_audio_devices`, `juce_gui_extra`).
- Параметри збірки: `LIGHTHOST_JUCE_DIR`, `LIGHTHOST_VST2_SDK`, `LIGHTHOST_ASIO_SDK`. Версія JUCE закріплена (`GIT_TAG 8.0.10`).
- Тести вмикає `-DLIGHTHOST_BUILD_TESTS=ON` (`tests/CMakeLists.txt`). Новий тестовий `.cpp` додавай там, Python-тести називай `tests/test_*.py`: `unittest discover` підхопить їх сам.
- Зміна має збиратися і на Linux (`build-linux.sh`), і на Windows (CI). Кожен коміт у `main` запускає збірку на обох системах і тести на Linux.

## Перевірка змін

1. Збірка: `./build-linux.sh` (`SKIP_DEPS=1`, якщо залежності вже стоять; для паралелізму на слабкій машині краще `cmake --build build -j2`, інакше можливе OOM). Результат: `build/LightHost_artefacts/Release/LightHost`.
2. Після пушу перевір CI: `gh run list -R YouRlittleBetraYal/Newhost --limit 1`. Потрібні обидві роботи (`windows`, `linux`) зі статусом success.
3. Тести (Linux, без звукової карти, деталі в `tests/README.md`): `cmake -S . -B build -G Ninja -DLIGHTHOST_BUILD_TESTS=ON && cmake --build build --target LHTests && ctest --test-dir build --output-on-failure`. Потрібні `jackd2`, `xvfb`, `python3-numpy`, `python3-jack-client`. Вони покривають маршрутизацію й ланцюжки плагінів, збереження стану, відновлення пристрою, діагностику й міст до virtual cable. Не покриті інтерфейс, пресети, Windows, ASIO, реальні пристрої: їх перевіряй вручну (знімок екрана під Xvfb: `import -window root`).
   - **Зміна обробки сигналу чи маршрутизації:** додай або онови випадок у `tests/test_routing.py`. Очікування виводь із задуму, а не з виводу програми.
   - **Зміна формату налаштувань:** `tests/test_persistence.py` і `write_settings` у `tests/harness/lhtest.py` мають описувати той самий формат.
4. Продуктивність: `python3 tests/perf/bench.py ab СТАРА НОВА` порівнює дві збірки по черзі. `LIGHTHOST_STATS=1` друкує раз на секунду `avg`, `max`, `cpu`, `overloads`, `xruns`, `bridge_under`, `bridge_over`, `lock_misses`. `LIGHTHOST_STATS=2` додає час кожного ланцюжка й плагіна. Порівнюй збірки по черзі (A-B-A-B): шум близько ±10 %, а ядро пісочниці не реалтаймове, тому `max` і xrun'и там ненадійні.
5. Windows, ASIO і реальні пристрої локально перевірити не можна: лише збірка в CI.
