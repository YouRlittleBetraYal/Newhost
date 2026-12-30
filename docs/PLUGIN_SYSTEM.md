# Система плагінів

Код: `Source/EngineChains.cpp` (життєвий цикл слотів), `Source/EngineState.cpp` (стан), `Source/EngineTypes.h` (`PluginSlot`), `Source/PluginWindow.*` (редактори), `Source/SettingsView.cpp` (сканування). Як слот потрапляє в аудіопотік: `AUDIO_ENGINE.md`.

## Формати

Ввімкнені макросами в `CMakeLists.txt`: VST3 завжди (`JUCE_PLUGINHOST_VST3=1`), LV2 на Linux, AU на macOS, VST2 лише коли заданий `LIGHTHOST_VST2_SDK`. LADSPA вимкнено. `formatManager.addDefaultFormats()` у конструкторі рушія реєструє ті формати, що JUCE зібрав за цими макросами.

## Бібліотека плагінів

- `KnownPluginList` належить рушію (`getKnownPlugins`). Він зберігається під ключем `pluginList` щоразу, як список змінюється (`changeListenerCallback`).
- Сканує вікно «Plugin library» (`PluginManagerWindow` у `SettingsView.cpp`, це `PluginListComponent`). Файл `RecentlyCrashedPluginsList` поряд з файлом налаштувань це «педаль мертвої людини» JUCE: плагін, що обвалив сканування, потрапляє в чорний список (`getDeadMansPedalFile`).
- У меню «додати плагін» (`MainComponent::showAddPluginMenu`) показуються всі, що не є інструментами (`isInstrument`). За кількістю каналів не фільтрується.

## `PluginSlot`

Один запис ланцюжка: `uid` (унікальний у сесії, за ним UI і рушій знаходять слот: `findSlot`), опис плагіна, екземпляр, прапорець `bypassed` (атомарний), `pendingState`, `loadError`, лічильник часу та кеш розкладки каналів.

Якщо плагін не завантажився (видалений, помилка), слот усе одно існує: `instance == nullptr`, `loadError` описує причину, а останній збережений стан лежить у `pendingState`. Такий слот пропускається в обробці, показується в UI з позначкою і при збереженні записує старий стан назад, тож нічого не губиться.

## Операції (потік повідомлень)

| Метод | Що відбувається |
|---|---|
| `addPlugin` | `createPluginInstanceAsync`, у зворотному виклику `prepareInstance`, `refreshChannelInfo`, слот у кінець ланцюжка, `publishChains` |
| `removePlugin` | Спершу `onSlotWillBeRemoved` (UI закриває редактор), потім слот зникає з `slots`, `publishChains` |
| `movePlugin` | Лише міняє порядок вказівників у `slots` і публікує. Екземпляри не чіпаються |
| `setBypassed` | Лише атомарний прапорець (`saveState` + сповіщення UI) |
| `setMasterBypass` | Атомарний прапорець, плагіни не чіпаються |
| `setRoutingMode` | `reconfigureAllPlugins`: кожен плагін призупиняється, `releaseResources`, нова розкладка, `prepareToPlay`, `refreshChannelInfo`, відновлення |

`publishChains()` після обміну видаленого слота знищує його на потоці повідомлень, поза аудіо-замком. Після публікації (якщо немає завантаження стану) викликаються `saveState()` і `sendChangeMessage()`.

## Розкладка каналів

`applyChannelLayout` (`EngineChains.cpp`) просить у плагіна розкладку: у режимі `split` спершу моно (перша вхідна і перша вихідна шини), і якщо плагін її не підтримує, стерео. У режимі `stereo` одразу стерео. Якщо плагін не приймає й стерео, розкладка лишається як була. `prepareInstance` викликає її двічі навколо `enableAllBuses()` (деякі плагіни дають шини лише після цього). Кількість каналів, яку бачить аудіопотік, це `max(входи, виходи)` у `PluginSlot::cachedChannels`, а `cachedMonoOut` означає, що головна вихідна шина має один канал.

## Стан плагіна

- **Збереження** (`createChainXml`): для кожного слота `SLOT bypassed=...` з дочірніми `PLUGIN` (опис) і `STATE` (`getStateInformation` у base64; для незавантаженого слота це `pendingState`). Ланцюжок записується як `LIGHTHOST_CHAIN` (налаштування) або `CHAIN index=N` (пресет). Формат версії 2.
- **Завантаження** (`loadChain`): синхронний `createPluginInstance` для кожного слота, потім `setStateInformation` і `prepareInstance`. Невдача дає слот без екземпляра (див. вище).
- **Коли пишеться:** після кожної структурної зміни, gain/mute входу, змін виходів, при виході, а також таймером раз на 60 с, лише поки відкрито хоч один редактор (параметри плагінів змінюються лише в редакторі), і раз на 10 хвилин інакше (`timerCallback`).
- Пресет зберігає ланцюжки з станами плагінів, режим, `masterBypass`, смуги входів і виходи (`savePreset` / `loadPreset`). Формат: `ARCHITECTURE.md`.

## Редактори

`PluginWindowManager` (`PluginWindow.*`) тримає відкриті вікна за `uid`. `PluginWindow` бере `createEditorIfNeeded()`, а якщо плагін не має редактора, показує `GenericAudioProcessorEditor`. Вікно з рамкою ОС, бо редактори плагінів малюють себе самі. `MainComponent::openEditor (uid)` знаходить слот і викликає `show`. `closeAll` викликає деструктор `MainComponent`. `hasOpenWindows()` це те, що рушій питає колбеком `hasOpenEditors`, вирішуючи, як часто автозбережувати.
