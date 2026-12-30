# Архітектура Light Host 2

Список файлів і «де що шукати» див. у `/CLAUDE.md`. Тут описано, як частини зв'язані між собою. Обробка сигналу: `AUDIO_ENGINE.md`. Плагіни: `PLUGIN_SYSTEM.md`.

## Шари

```
Main.cpp ──► AudioEngine ◄── (публічний API, ChangeBroadcaster, колбеки) ── MainComponent
   │            │                                                              ├─ ChainView  (ColumnsHolder → ChainColumn → SlotCard)
   │            ├─ EngineTypes.h (структури)                                    ├─ OutputsView (OutputsPanel → OutputRow)
   │            ├─ OutputBridge.h (другий пристрій)                             ├─ SettingsView (фабрики)
   └─► MainComponent ─► PluginWindowManager                                     └─ LevelMeter, Theme
```

- **Рушій** (`AudioEngine`) не знає про UI. Єдине, що він отримує від UI, це два колбеки: `hasOpenEditors` і `onSlotWillBeRemoved` (ставить `MainComponent`).
- **UI** користується лише публічним API рушія й `PluginSlot`/`OutputRoute` з `EngineTypes.h`. Приватних полів рушія він не торкається.
- **`AudioEngine` це один клас**, реалізований у п'яти `.cpp` за підсистемами. Розбиття файлове, не архітектурне: усі методи мають доступ до всього стану.

## Потоки

| Потік | Що виконує |
|---|---|
| Повідомлень (UI) | Увесь публічний API `AudioEngine`, UI, таймери (`timerCallback` автозбереження 60 с, `recoveryTimer` 2 с, `statsTimer` 1 с, таймер UI 30 Гц), завантаження і знищення плагінів |
| Аудіо головного пристрою | `audioDeviceIOCallbackWithContext` → `processChunk` (`EngineProcess.cpp`) |
| Аудіо другого пристрою (кожен virtual cable) | `OutputBridge::audioDeviceIOCallbackWithContext`, свій потік у кожного пристрою |

Потік повідомлень і аудіопотік обмінюються тільки через атомарні поля та «подвійні вигляди» (`slots` / `audioSlots`, `routes` / `audioRoutes`), що міняються під `SpinLock`. Механіка: `AUDIO_ENGINE.md`.

## Володіння

- `AudioEngine` володіє `deviceManager`, `formatManager`, `knownPlugins`, масивом `chains[maxChains]` (8), списком `routes`.
- `Chain` має два вектори `shared_ptr<PluginSlot>`: `slots` (вигляд потоку повідомлень) і `audioSlots` (вигляд аудіопотоку).
- `OutputRoute` (виходи) володіє `OutputBridge` і, для виходу на другий пристрій, власним `AudioDeviceManager`.
- `MainComponent` володіє UI, вікнами редакторів (`PluginWindowManager`), вікном налаштувань і бібліотеки плагінів.
- Один вхід це одна «смуга» (`InputStrip`: gain, mute) і один ланцюжок. У режимі `stereo` ланцюжок на пару входів, смуга теж одна на пару.

## Оновлення UI

1. Рушій після зміни структури викликає `sendChangeMessage()`.
2. `MainComponent::changeListenerCallback` перебудовує колонки (`columnsHolder->refreshAll`), панель виходів (`outputsPanel->rebuild`) і статус.
3. Рівні й стан, що швидко змінюються, UI опитує сам таймером 30 Гц: `takeInputPeak`, `takeOutputPeak`, `AudioEngine::takeRoutePeak` (читання скидає значення).

## Збереження

Файл налаштувань це XML `PropertiesFile`. Його задає `Main.cpp`: `~/.config/LightHost/Light Host.settings` на Linux, `%APPDATA%\LightHost\` на Windows. З `--multi-instance=NAME` суфікс стає `NAME.settings`.

| Ключ | Що | Хто пише |
|---|---|---|
| `pluginList` | Список відомих плагінів | `changeListenerCallback` (`AudioEngine.cpp`) |
| `audioDeviceState` | Основний пристрій | `saveAudioDeviceState` |
| `chain`, `chainB`, `chain2`..`chain7` | Ланцюжки (`LIGHTHOST_CHAIN`, версія 2) | `saveState` |
| `outputRoutes` | Виходи (`ROUTES`) | `saveState` |
| `inGainDb<N>`, `inMuted<N>` | Смуги входів | `saveState` |
| `routingMode`, `masterBypass`, `cableLatency` | Режим, загальний bypass, режим затримки кабелю | `saveState`, `setCableLatencyMode` |
| `mainWindowState`, `closeToTray`, `startMinimised` | Вікно і трей | `Main.cpp`, `SettingsView.cpp` |

Старі ключі `externalOutput`, `monitorMainOutput`, `outputMode`, `outputDeviceState` читаються один раз для міграції, якщо `outputRoutes` ще немає (`loadRoutes`).

**Пресети:** `<папка налаштувань>/Presets/<ім'я>.lhpreset`, XML `LIGHTHOST_PRESET` (атрибути `routingMode`, `masterBypass`; дочірні `CHAIN index=N`, `INPUTS`, `ROUTES`). Завантаження пресету скидає ланцюжки, а потім збирає їх за файлом (`loadPreset`).

`saveState()` записує *все*, включно зі станом кожного плагіна (`getStateInformation`), і викликається після кожної структурної зміни, а також при зміні gain/mute входу та параметрів виходів. Тому будь-яка нова зміна стану, що має пережити перезапуск, має потрапляти в `saveState`/`loadState` (і в пресет, якщо вона частина налаштування).

## Життєвий цикл

- **Старт:** `initialise` створює налаштування і рушій. Конструктор рушія завантажує список плагінів, відкриває пристрій (на першому запуску перевага ASIO, якщо є драйвер), читає стан (`loadState`, `loadRoutes`), реєструє аудіоколбек і запускає таймери.
- **Зміна пристрою:** `deviceManager` сповіщає `changeListenerCallback`, той зберігає налаштування пристрою й сповіщає UI. `audioDeviceAboutToStart` переналаштовує буфери й плагіни.
- **Зникнення пристрою:** `recoverDevices` кожні 2 с пробує відкрити його знову (основний і кожен вихід). Потрібне налаштування зберігається окремо (`pendingMainSetup`, `OutputRoute::pendingSetup`), бо невдала спроба стирає імена в менеджері.
- **Вихід:** деструктор зупиняє таймери, робить `saveState`, закриває пристрої, знімає аудіовигляди й вивільняє плагіни.

## Залежності файлів (за `#include`)

```
EngineTypes.h ──► OutputBridge.h
AudioEngine.h ──► EngineTypes.h          (усі Engine*.cpp включають лише AudioEngine.h)
PluginWindow.h ─► EngineTypes.h
ChainView.h ───► AudioEngine.h, LevelMeter.h
MainComponent.h ► AudioEngine.h, PluginWindow.h, Theme.h
OutputsView.h, SettingsView.h: самодостатні (наперед оголошують класи)
ChainView.cpp, OutputsView.cpp ─► MainComponent.h (викликають openEditor, showAddPluginMenu, ...)
MainComponent.cpp ─► ChainView.h, OutputsView.h, SettingsView.h
```

Циклічних включень немає. Є взаємне знання на рівні класів: колонка (`ChainColumn`) тримає `MainComponent&` як власника, а `MainComponent` володіє колонками. Воно розірване наперед оголошеннями.
