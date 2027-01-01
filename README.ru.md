# PSP Debug Bridge (pspdb)

[English](README.md) | **Русский**

Управление PSP с ПК по USB или Wi-Fi, примерно как `adb` для Android: скриншоты, нажатия кнопок, живая картинка, обмен файлами, запуск игр и homebrew, перезагрузка и выключение, статистика батареи, собственный `printf` запущенной программы, список загруженных модулей и потоков. По USB карту памяти можно одной командой сделать USB-накопителем на ПК и вернуть обратно.

Сделано для удалённой настройки, проверки и автоматизации PSP — например, скриптом или ИИ-агентом. Для игры по сети не предназначено.

Проверено на PSP-3000 с 6.61, ARK-5 (5.3.0) и cIPL: в XMB, в играх UMD/ISO и в homebrew.

До версии 1.6 проект назывался RemoteControl. Как обновиться — в разделе [Обновление с RemoteControl 1.x](docs/setup.ru.md#обновление-с-remotecontrol-1x).

![pspdb shot: XMB на PSP, снимок с ПК](docs/xmb-shot.png)

История версий — [CHANGELOG.md](CHANGELOG.md).

## Команды

Команды pspdb делятся на три группы. `pspdb` здесь означает `python pc/pspdb.py` (или обёртки `pc/pspdb` / `pc/pspdb.cmd`; добавь `pc/` в PATH, чтобы писать просто `pspdb`). Полный список команд — `pspdb --help`.

### Основные — как `adb`

| adb | pspdb |
|---|---|
| `adb devices` | `pspdb ping`, `pspdb find` |
| `adb push / pull` | `pspdb put / get` (файлы или целые папки, после записи сверяются) |
| `adb shell ls / rm / mkdir` | `pspdb ls / rm / mkdir` |
| `adb exec-out screencap` | `pspdb shot` (XMB, игры, меню HOME, окна сохранения) |
| `scrcpy` | `pspdb view` (живая картинка в окне; клавиши в окне идут на PSP) |
| `adb shell screenrecord` | `pspdb video ФАЙЛ [СЕКУНДЫ]` (без звука) |
| `adb shell input` | `pspdb press / hold / stick / home` |
| `adb shell am start` | `pspdb run` (ISO/CSO или EBOOT.PBP) |
| `am force-stop` | `pspdb exit` (выйти из игры в XMB) |
| `adb reboot` | `pspdb reboot xmb / cold / off` |
| `dumpsys battery` | `pspdb info`, `pspdb battery` (плагин пишет состояние батареи раз в минуту) |
| `logcat` | `pspdb output` (собственный stdout/stderr запущенной программы; см. [Для разработчиков](docs/developer.ru.md#вывод-программы)) и `pspdb log` (лог самого плагина) |
| `adb usb` / `adb tcpip` | `pspdb --usb ...` / `pspdb --wifi ...` (по умолчанию USB, если кабель подключён) |
| — | `pspdb usb storage` / `pspdb usb back` (карта памяти как USB-накопитель на ПК и обратно) |
| — | `pspdb screen off/on` (погасить подсветку, связь остаётся; wake-on-LAN у PSP нет) |
| — | `pspdb bright 0..3` / `pspdb bright 50%` (яркость ЖК: уровень как у физической кнопки или процент) |
| — | `pspdb panel off/on` (погасить саму ЖК-панель, а не только подсветку: матрица обесточена, выгорать нечему; связь остаётся) |
| — | `pspdb fps` (частота кадров игры или XMB) |
| — | `pspdb script file.txt` (команды pspdb из файла, остановка на первой ошибке) |

### Для разработчиков → [docs/developer.ru.md](docs/developer.ru.md)

- `pspdb output` — собственный `printf` запущенной программы, вживую по USB или Wi-Fi, с самого её старта
- `pspdb crash` — последнее падение (причина, EPC, регистры, модуль + смещение); `pspdb symbolize app.elf` превращает его в функции и строки исходника
- `pspdb test` — прогнать сценарий, проверить экран, получить код выхода (для CI)
- `pspdb profile` — семплирующий профилировщик: на что программа тратит время
- `pspdb mem` / `peek` / `trace` / `modlog` — раскладка памяти, дампы и трассы выделений
- `pspdb load x.prx [stop]` — загрузить или выгрузить модуль без перезагрузки
- `pspdb plugins` — установка, переключение и удаление плагинов ARK с откатом; `pspdb settings` — настройки ARK

### Для игр → [docs/games.ru.md](docs/games.ru.md)

- `pspdb scan` / `poke` / `freeze` / `cheat` — найти значение в памяти, поменять, удержать или сделать код CWCheat
- `pspdb saves` — копии сейвов игр со всеми версиями
- `pspdb record` / `replay` — запись и проигрывание нажатий

## Как это работает

Две части: `pspdb.prx` — плагин ядра, который ARK загружает в XMB, в играх и в homebrew (кнопки, экран и собственное USB-устройство), и `pspdb_net.prx` — пользовательский модуль для Wi-Fi (TCP 5560, широковещательный UDP `RCFIND` на 5561). Оба канала говорят на одном протоколе и выполняют один код команд; на каждом по одному клиенту с ПК, и PSP выполняет по одной команде за раз.

Вся механика — память USB против Wi-Fi, как сеть делится с программой, которая поднимает свою, сетевые экраны в XMB, лог падений, сторож без присмотра и стек вызовов — в [docs/how-it-works.ru.md](docs/how-it-works.ru.md).

## Установка

1. Скачай `pspdb-<версия>.zip` из [Releases](../../releases) или собери сам (см. ниже).
2. Проще всего: положи `PSP/GAME/pspdb_setup/EBOOT.PBP` из zip в `ms0:/PSP/GAME/pspdb_setup/` на карте памяти. Этот один файл несёт весь плагин. (В zip плагин лежит и обычными файлами в `SEPLUGINS/pspdb/`, для установки вручную, и утилита для ПК в `pc/`, она остаётся на ПК.)
3. На PSP открой Игра → Карта памяти → *PSP Debug Bridge setup* и нажми X. Программа запишет плагин в `ms0:/SEPLUGINS/pspdb/` (существующий `pspdb.ini` с твоими настройками остаётся), добавит три строки ниже в `ms0:/SEPLUGINS/PLUGINS.TXT` (или включит их), выключит старый RemoteControl 1.x и сохранит копию прежнего файла как `PLUGINS.TXT.pspdb-backup`. Повторное X с более новой программой обновляет плагин; треугольник выключает плагин. (Если стоит плагин категорий вроде `category_lite`, положи папку `pspdb_setup` в одну из своих папок `CAT_…`, иначе программа не появится в списке.) Либо добавь строки вручную в `ms0:/SEPLUGINS/PLUGINS.TXT`:
   ```
   vsh, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   umd, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   homebrew, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   ```
4. Для Wi-Fi: в `pspdb.ini` укажи в `ssid=` свою сеть. Она уже должна быть сохранена на PSP в «Настройки → Настройки сети». Если оставить `ssid=` пустым, берётся первое сохранённое подключение. На PSP включи переключатель WLAN и выключи автоматический переход в режим сна, иначе Wi-Fi отключается.
5. Перезапусти PSP. Плагин отвечает примерно через 20 секунд.
6. Для USB — раздел [Настройка USB](docs/setup.ru.md#настройка-usb).

**Если PSP не загружается,** включи её с зажатой R: откроется меню восстановления ARK, там выключи плагин. Если это случилось после `pspdb plugins`, сначала просто выключи её и включи снова: см. [Менеджер плагинов](docs/developer.ru.md#менеджер-плагинов).

Плагин пишет лог в `ms0:/SEPLUGINS/pspdb/pspdb.log`. Строки помечены `[k]` для части в ядре и `[n]` для сетевой части. После 32 КБ лог начинается заново, а полный остаётся как `pspdb.old.log`.

Утилита на ПК, драйвер USB, Wi-Fi без роутера, работа вместе с PSPLink и все настройки `pspdb.ini` — в [docs/setup.ru.md](docs/setup.ru.md).

## Статус: бета

Проверено на одной PSP-3000 (6.61, ARK 5.3.0 + cIPL) и Windows 10. Остальное — присылайте отчёты:

| | Проверено | Не проверено |
|---|---|---|
| PSP | PSP-3000 | PSP-1000, 2000, Street, Go; PS Vita (Adrenaline) |
| Прошивка / CFW | 6.61, ARK 5.3.0 | другие версии ARK, PRO, ME, 6.60 |
| ПК | Windows 10 (USB, Wi-Fi, PSPLink) | Windows 11, macOS; Linux: USB и PSPLink (Wi-Fi на Linux проверен из Ubuntu 24.04 в WSL: ping, shot, get, put, ls, rm, press, battery) |
| Батарея | одна неоригинальная | штатная |

Открывай issue с выводом `pspdb info`, моделью PSP, прошивкой/CFW и что делал. Поддержка — по возможности, один автор и одна PSP. Прочитай [SECURITY.md](SECURITY.md) перед использованием в чужой сети. Не связано с Sony и не одобрено ею; используй на свой риск.

## Ограничения

- Один клиент с ПК на канал.
- Входа нет, пока его не задашь: любой в Wi-Fi-сети PSP или на её кабеле может ей пользоваться; `allow=` и `password=` в `pspdb.ini` ограничивают Wi-Fi, но ничего не шифруют (см. [SECURITY.md](SECURITY.md)). `put`, `copy`, `rm` и `mkdir` отказывают на собственной флеш-памяти PSP (`flash0:`, `flash1:`, ...).
- По USB в игре Wi-Fi на этот запуск остаётся выключенным (при `usb_skips_wifi=1`); если вынуть кабель, он не поднимется.
- `pspdb usb storage` работает только в XMB.
- Из PSPLink не выйти кнопкой HOME (выходи `pspdb exit` или `exit` в pspsh), а с PSPLink старее 26 декабря 2026 на Windows после перезапуска usbhostfs_pc нужно переподключить кабель (см. [Вместе с PSPLink](docs/setup.ru.md#вместе-с-psplink)).
- Под отладочным каналом PSP заряжается от USB только при ~70 % и ниже (см. [Зарядка от USB](docs/setup.ru.md#настройка-usb)).
- С «Автоматическим соединением USB» каждое подключение кабеля в XMB сначала открывает «USB-соединение» XMB; отладочный канал возвращается, когда кабель вынут и вставлен снова или когда из этого экрана вышли.
- Большой файл по Wi-Fi во время игры идёт медленно: игра оставляет сети мало памяти.
- ARK не открывает своё VSH-меню одной кнопкой SELECT, пока PSP держит Wi-Fi через DHCP, — это собственная проверка ARK. Нажми **L+R+SELECT** или пропиши статический IP в профиле Wi-Fi на PSP.
- Проверено только на PSP-3000 с ARK-5. PS Vita (Adrenaline) и PSP Go не проверялись.
- **PSP Go и другие модели (написано, на устройстве не проверено).** `pspdb info` называет модель (`model=`), короткий номер этой PSP, полученный из её адреса Wi-Fi (`id=`, сам адрес не показывается), и диск, с которого запущен плагин (`root=`; на PSP Go ещё `ef_free_mb`/`ef_total_mb`). Если PSP Go держит плагины во встроенной памяти, запускай программу установки оттуда (`ef0:/PSP/GAME/pspdb_setup/`): она запишет плагин и его строки `PLUGINS.TXT` на `ef0:`. Тогда плагин держит свои файлы и проверку загрузки `PLUGINS.TXT` на `ef0:`, и `pspdb plugins`, `saves`, `settings`, `log`, `crash` и `battery` тоже работают с `ef0:`. `pspdb usb storage` по-прежнему отдаёт только карту памяти (M2). Всё это проверено тестами на ПК; на настоящей PSP Go никто не запускал.

## Сборка

Нужен [PSPDEV](https://pspdev.github.io); собирается релизом v20261203, в SDK которого есть заголовки и библиотеки ARK `systemctrl`.

```
PSPDEV=/path/to/pspdev ./build.sh          # -> dist/SEPLUGINS/pspdb/
PSPDEV=/path/to/pspdev ./build.sh clean    # после изменения заголовка
tools/package.sh                           # -> dist/pspdb-<версия>.zip
python -m unittest discover tests          # тесты утилиты на ПК, PSP не нужна
sh tests/host/run.sh                       # защита PLUGINS.TXT плагина, запускается на ПК (gcc)
```

GitHub Actions (`.github/workflows/build.yml`) собирает так же в образе `pspdev/pspdev:v20261203` и сохраняет zip как артефакт запуска.

На Windows собирай из WSL. `tools/testprx` — небольшой тестовый модуль для `pspdb load`.

## Похожие проекты

- [PSPLink](https://github.com/pspdev/psplinkusb) (USB). У версии [2.0](https://github.com/173210/psplink) есть ещё сетевая оболочка по Wi-Fi. Это классическая оболочка разработчика: доступ к файлам, загрузка модулей prx, списки модулей и потоков, сброс. Ей нужен USB-кабель или старое ядро 1.5 для режима Wi-Fi; живой картинки и нажатий кнопок нет.
- [psp-usb-capture](https://github.com/AfinaLoves/psp-usb-capture) (USB): передача экрана и звука из игр. Его драйвер USB-устройства (MIT) — основа `plugin/kernel/usb.c`.
- [RemotePSP](https://github.com/noxxUY/RemotePSP) (Wi-Fi): передаёт экран PSP на ПК, в XMB и в играх. Тоже плагин ядра плюс сетевой модуль. Его устройство изучалось, но код не брался; лицензии у него нет. Только просмотр: ни кнопок, ни файлов, ни команд.
- [PSP-Stream](https://github.com/k7vinilstorage/PSP-Stream) (Wi-Fi) работает наоборот: экран ПК идёт на PSP, а кнопки PSP — обратно на ПК.
- [RemoteJoyLite](https://github.com/PSP-Archive/RemoteJoyLite) и [RemoteJoy+](https://github.com/luqmana/RemoteJoyPlus) (USB): экран PSP на ПК и управление с ПК.
- [pspurp-link](https://github.com/cosh03/pspurp-link) (USB): на основе PSPLink, с удалённым вводом для автотестов.
- [vitacompanion](https://github.com/devnoname120/vitacompanion) (PS Vita, Wi-Fi): та же идея на Vita — FTP, командный порт и подмена ввода.

pspdb добавляет всё это по USB или Wi-Fi в одном плагине для современных ARK CFW. Он работает в XMB, в играх и в меню HOME. Утилита на ПК — одна команда, рассчитанная на скрипты. (Не путать с PSPDB — каталогом homebrew.)

## Использование ИИ

Код написан ИИ (Claude) под руководством автора и проверен на настоящей PSP.

## Лицензия

GPL-3.0, см. [LICENSE](LICENSE); тексты лицензий MIT и BSD-3-Clause для чужих частей — в [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). `plugin/kernel/usb.c` и `usb.h` взяты из psp-usb-capture, Copyright (c) 2026 AfinaLoves, по лицензии MIT; её уведомление сохранено в этих файлах. `plugin/kernel/crash_asm.S` взят из PSPLink (psplinkusb), Copyright (c) 2005-2007 James F и другие, по лицензии BSD-3-Clause; уведомление и текст лицензии сохранены в этом файле.
