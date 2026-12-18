# tiny-agent
tiny-agent
# TinyAgent ⚡

Сверхлегкий модульный агент телеметрии (метрики, логи, трейсы) для Linux на современном **C++20**, построенный по принципам **GitOps** и **Serverless Control Plane**.

Агент создан как минималистичная альтернатива тяжелым комбайнам (вроде Grafana Alloy / OpenTelemetry Collector): он не требует центрального управляющего бэкенда, потребляет **5–15 МБ RAM**, не имеет пауз сборщика мусора и сам собирает свою конфигурацию из статических файлов по тегам окружения.

---

## ✨ Ключевые особенности

* **Zero Backend Control Plane:** Конфигурации могут лежать где угодно — в приватном/публичном репозитории GitHub, S3-бакете или на обычном Nginx/Caddy.
* **Tag-Based Config Discovery:** Агент читает свои теги из переменных окружения (`AGENT_TAGS="LINUX,DOCKER,PROD"`), фильтрует общий индекс `manifest.json`, скачивает только подходящие куски конфигов и склеивает их по приоритетам (`DeepMerge`).
* **Динамический жизненный цикл модулей:** На основе итогового склеенного JSON-конфига ядро само решает, какие модули (`metrics`, `logs`, `traces`) должны работать прямо сейчас, а какие нужно остановить и выгрузить из памяти.
* **Модульная компиляция (CMake):** Ненужные модули можно полностью исключить на этапе сборки флагами `-DENABLE_LOGS=OFF`, получив минимальный бинарный файл.
* **Минимальный оверхед на сеть и CPU:** Поддержка `ETag` / `If-None-Match` (`304 Not Modified`) для проверки обновлений манифеста и локальное кэширование файлов конфигов по `SHA-256`.

---

## 🏗 Архитектура

Система разделена на **Ядро управления (`ControlPlane`)** и **Независимые рабочие модули (`IModule`)**.

```text
+-------------------------------------------------------------------+

|                    Static Hosting (GitHub / S3 / Nginx)           |
|  [manifest.json]   [linux-base.json]   [docker.json]   [prod.json]|
+---------------------------------+---------------------------------+
                                  | HTTPS (Bearer / Basic + ETag)
                                  v
+-------------------------------------------------------------------+

|                        TinyAgent (C++20)                          |
|                                                                   |
|  1. HttpFetcher ──► Скачивает manifest.json (кэш по ETag)         |
|         │                                                         |
|  2. TagMatcher  ──► Фильтрует по AGENT_TAGS и сортирует по        |
|         │           priority                                      |
|  3. DeepMerger  ──► Скачивает нужные файлы (кэш по SHA-256) и     |
|         │           склеивает в единый Effective Config           |
|         ▼                                                         |
|  4. ControlPlane (Диспетчер модулей)                              |
|         ├──► [MetricsModule] (активен, если есть секция "metrics")|
|         ├──► [LogsModule]    (активен, если есть секция "logs")   |
|         └──► [TracesModule]  (остановлен, если секции нет)        |
+-------------------------------------------------------------------+
```

### Как работает склейка конфигов (`DeepMerge`)
1. Агент получает список подходящих файлов и сортирует их по возрастанию поля `priority`.
2. **Объекты (`{}`):** рекурсивно объединяются; при совпадении ключей побеждает файл с более высоким `priority`.
3. **Массивы (`[]`):** объединяются с дедупликацией (например, пути к лог-файлам из разных конфигов складываются в единый список).
4. **Примитивы:** перезаписываются более приоритетным значением.

---

## 📂 Структура проекта

```text
tiny-agent/
├── CMakeLists.txt             # Конфигурация сборки и флаги включения модулей
├── include/
│   ├── i_module.hpp           # Базовый интерфейс IModule (start, stop, reload_if_changed)
│   └── config_engine.hpp      # Заголовки HttpFetcher, TagMatcher, DeepMerger, ControlPlane
├── src/
│   ├── main.cpp               # Точка входа, парсинг CLI-флагов и ENV, обработка сигналов
│   └── config_engine.cpp      # Реализация загрузки, кэширования, фильтрации и склейки
└── modules/
    ├── metrics_module.hpp     # Сбор системных метрик Linux (/proc)
    └── logs_module.hpp        # Чтение лог-файлов (inotify / offset)
```

---

## 🛠 Сборка

### Требования
* Компилятор с поддержкой **C++20** (GCC 11+, Clang 14+)
* **CMake** 3.20+
* **OpenSSL** (`libssl-dev` в Ubuntu/Debian)

*(Зависимости `nlohmann/json` и `cpp-httplib` подтягиваются автоматически через CMake `FetchContent`)*

### Команды сборки
```bash
# Release-сборка со всеми включенными модулями
cmake -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_METRICS=ON \
  -DENABLE_LOGS=ON \
  -DENABLE_TRACES=OFF

cmake --build build -j\$(nproc)
```

Для разработки и отлова утечек памяти доступна Debug-сборка с включенными `AddressSanitizer` и `UndefinedBehaviorSanitizer`:
```bash
cmake -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j\$(nproc)
```

---

## 🚀 Запуск и настройка

Параметры можно передавать через **переменные окружения** (рекомендуется для Docker / systemd) или **флаги командной строки**.

### Параметры конфигурации

| Переменная ENV | Флаг CLI | По умолчанию | Описание |
| :--- | :--- | :--- | :--- |
| `CONFIG_URL` | `--config-url=` | `http://127.0.0.1:8080` | Базовый URL папки, где лежит `manifest.json` |
| `AGENT_TAGS` | `--tags=` | `LINUX` | Теги текущего хоста через запятую |
| `AUTH_TYPE` | `--auth-type=` | `none` | Тип авторизации: `none`, `bearer`, `basic` |
| `AUTH_TOKEN` | `--auth-token=` | `""` | Токен для `bearer` (например, GitHub PAT) |
| `AUTH_USER` | `--auth-user=` | `""` | Логин для `basic` авторизации |
| `AUTH_PASS` | `--auth-pass=` | `""` | Пароль для `basic` авторизации |
| `POLL_INTERVAL` | `--interval=` | `20` | Интервал проверки обновлений (в секундах) |

### Примеры запуска

**1. Работа через приватный репозиторий GitHub:**
```bash
CONFIG_URL="https://githubusercontent.com" \
AUTH_TYPE="bearer" \
AUTH_TOKEN="ghp_your_github_token" \
AGENT_TAGS="LINUX,DOCKER,PROD" \
./build/tiny_agent
```

**2. Работа через обычный веб-сервер (Nginx/Caddy) с Basic Auth:**
```bash
./build/tiny_agent \
  --config-url="https://example.com" \
  --auth-type="basic" \
  --auth-user="agent" \
  --auth-pass="secret123" \
  --tags="LINUX,NGINX" \
  --interval=15
```

---

## 📄 Формат файлов конфигурации

### 1. Индексный файл `manifest.json`
Описывает доступные фрагменты конфигураций и правила их применения:

```json
{
  "configs": [
    {
      "file": "linux-base.json",
      "tags": ["LINUX"],
      "match": "all",
      "priority": 10,
      "sha256": "e3b0c44298fc1c149afbf4c8996fb924"
    },
    {
      "file": "docker-logs.json",
      "tags": ["LINUX", "DOCKER"],
      "match": "all",
      "priority": 20,
      "sha256": "8f434346648f6b96df89dda901c5176b"
    },
    {
      "file": "alert-nodes.json",
      "tags": ["PROD", "STAGING"],
      "match": "any",
      "priority": 30,
      "sha256": "2c26b46b68ffc68ff99b453c1d304134"
    }
  ]
}
```
* `match`: `"all"` — у агента должны присутствовать **все** указанные теги; `"any"` — достаточно **любого** одного тега.
* `priority`: порядок наложения (меньше → раньше, больше → перезаписывает предыдущие).
* `sha256`: версия/хэш файла для локального кэширования без повторного скачивания.

### 2. Фрагменты конфигов (`linux-base.json` и `docker-logs.json`)

**`linux-base.json`:**
```json
{
  "poll_interval_sec": 15,
  "metrics": {
    "enabled": true,
    "scrape_interval_sec": 10,
    "push_url": "http://victoria-metrics:8428/api/v1/write"
  }
}
```

**`docker-logs.json`:**
```json
{
  "metrics": {
    "scrape_interval_sec": 5
  },
  "logs": {
    "enabled": true,
    "paths": ["/var/lib/docker/containers/*/*-json.log"],
    "push_url": "http://loki:3100/loki/api/v1/push"
  }
}
```

---

## 🗺 Roadmap

- [x] Ядро `ControlPlane` с опросом статических серверов и кэшированием по `ETag` / `SHA-256`
- [x] Фильтрация конфигов по тегам (`TagMatcher`) и глубокая склейка (`DeepMerger`)
- [x] Модульная архитектура на базе `IModule` и `std::jthread`
- [ ] Потокобезопасный `RingBuffer` фиксированного размера с защитой от OOM (Backpressure)
- [ ] Фоновый батч-отправщик со сжатием `zstd` / `snappy`
- [ ] Полноценный сборщик логов на базе Linux `inotify` + сохранение `offset` на диск
- [ ] Однофайловый Web-редактор графов (`editor.html`) для визуальной сборки конфигов и генерации `manifest.json`
