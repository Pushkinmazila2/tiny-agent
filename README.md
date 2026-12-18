# TinyAgent ⚡

Сверхлегкий модульный агент телеметрии (метрики, логи, трейсы) для Linux на современном **C++20**, полностью совместимый с форматом конфигураций **Grafana Alloy (River)** и построенный по принципам **GitOps / Zero-Backend Control Plane**.

Агент создан как drop-in замена оригинальному Grafana Alloy на серверах, где критично потребление ресурсов: он не требует центрального бэкенда, укладывается в **5–15 МБ RAM**, не имеет пауз сборщика мусора и сам собирает свой пайплайн из `.alloy` файлов по тегам окружения.

---

## ✨ Ключевые особенности

* **Обратная совместимость с Grafana Alloy:** Использует нативный декларативный синтаксис `.alloy` (блоки `prometheus.*`, `loki.*`, `otelcol.*` и связи `forward_to`). Вы можете брать готовые конфиги от Alloy или рисовать графы в официальном визуальном редакторе Grafana Alloy Configurator.
* **Zero Backend Control Plane:** Конфигурации хранятся на любом статическом хостинге — в приватном/публичном репозитории GitHub, S3-бакете или на обычном Nginx/Caddy.
* **Tag-Based Config Discovery:** Агент читает свои теги из окружения (`AGENT_TAGS="LINUX,DOCKER,PROD"`), фильтрует индексный файл `manifest.json`, скачивает только подходящие `.alloy` модули и объединяет их с учетом приоритетов.
* **Динамическое управление модулями:** Встроенный River-парсер строит граф зависимостей (`forward_to`). Ядро само определяет, какие подсистемы (`metrics`, `logs`, `traces`) задействованы в графе, и запускает только нужные C++ модули.
* **Модульная компиляция (CMake):** Ненужные подсистемы можно полностью исключить на этапе сборки флагами `-DENABLE_LOGS=OFF` для максимальной экономии памяти и размера бинарника.
* **Минимальный сетевой оверхед:** Поддержка `ETag` / `If-None-Match` (`304 Not Modified`) для проверки изменений манифеста и локальное кэширование `.alloy` файлов по `SHA-256`.

---

## 🏗 Архитектура

Система разделена на **Ядро управления (`ControlPlane`)**, **River-движок (`RiverParser` + `GraphResolver`)** и **Независимые рабочие модули (`IModule`)**.

```text
+-----------------------------------------------------------------------+

|                Static Hosting (GitHub / S3 / Nginx)                   |
|  [manifest.json]   [linux-base.alloy]   [docker.alloy]   [prod.alloy] |
+-----------------------------------+-----------------------------------+
                                    | HTTPS (Bearer / Basic + ETag)
                                    v
+-----------------------------------------------------------------------+

|                         TinyAgent (C++20)                             |
|                                                                       |
|  1. HttpFetcher   ──► Качает manifest.json (кэш по ETag)              |
|         │                                                             |
|  2. TagMatcher    ──► Фильтрует по AGENT_TAGS и сортирует по priority |
|         │                                                             |
|  3. RiverMerger   ──► Скачивает .alloy файлы (кэш по SHA-256) и       |
|         │             объединяет AST (переопределение по priority)    |
|  4. GraphResolver ──► Разрешает ссылки forward_to и targets           |
|         ▼                                                             |
|  5. ControlPlane (Диспетчер модулей)                                  |
|         ├──► [MetricsModule] (если в графе есть prometheus.*)         |
|         ├──► [LogsModule]    (если в графе есть loki.*)               |
|         └──► [TracesModule]  (если в графе есть otelcol.*)            |
+-----------------------------------------------------------------------+
```

### Как объединяются `.alloy` файлы (`RiverMerger`)
1. Подходящие по тегам `.alloy` файлы скачиваются и парсятся в абстрактное синтаксическое дерево (AST).
2. Файлы применяются в порядке возрастания `priority`.
3. Если два файла объявляют компонент с одинаковым типом и меткой (например, `prometheus.remote_write "default"`), блок из файла с более высоким `priority` перезаписывает предыдущий. Уникальные блоки просто добавляются в общий граф.

---

## 🧩 Поддерживаемые компоненты Grafana Alloy

Агент поддерживает базовый набор компонентов, покрывающий 90% задач мониторинга без раздувания кодовой базы:

* **Метрики (`MetricsModule`):**
  * `prometheus.exporter.unix` — сбор системных метрик Linux напрямую из `/proc` и `/sys` (CPU, RAM, LoadAvg, сеть, диски).
  * `prometheus.scrape` — опрос локальных и удаленных HTTP-экспортеров.
  * `prometheus.relabel` — фильтрация и модификация лейблов.
  * `prometheus.remote_write` — отправка батчей со сжатием Snappy/Zstd.
* **Логи (`LogsModule`):**
  * `local.file_match` — поиск лог-файлов по маске (`glob`).
  * `loki.source.file` — чтение файлов через Linux `inotify` с сохранением позиции (`positions.yaml`).
  * `loki.source.docker` — чтение логов контейнеров через Docker Socket.
  * `loki.process` — базовые стадии фильтрации (`stage.drop`, `stage.regex`, `stage.labels`).
  * `loki.write` — батчевая отправка логов в Loki / VictoriaLogs.
* **Трейсы и OTLP (`TracesModule`):**
  * `otelcol.receiver.otlp` — прием метрик, логов и трейсов по HTTP/gRPC.
  * `otelcol.exporter.otlphttp` — пересылка в Tempo / Jaeger / ClickHouse.

---

## 📂 Структура проекта

```text
tiny-agent/
├── CMakeLists.txt             # Конфигурация сборки и флаги включения модулей
├── include/
│   ├── i_module.hpp           # Базовый интерфейс IModule (start, stop, reload_if_changed)
│   ├── config_engine.hpp      # HttpFetcher, TagMatcher, ControlPlane
│   └── river_parser.hpp       # Лексер, AST-парсер синтаксиса .alloy и GraphResolver
├── src/
│   ├── main.cpp               # Точка входа, парсинг CLI-флагов и ENV, обработка сигналов
│   ├── config_engine.cpp      # Загрузка, кэширование и диспетчеризация модулей
│   └── river_parser.cpp       # Разбор River HCL и связывание блоков по forward_to
└── modules/
    ├── metrics_module.hpp     # Исполнитель пайплайнов prometheus.*
    ├── logs_module.hpp        # Исполнитель пайплайнов loki.*
    └── traces_module.hpp      # Исполнитель пайплайнов otelcol.*
```

---

## 🛠 Сборка

### Требования
* Компилятор с поддержкой **C++20** (GCC 11+, Clang 14+)
* **CMake** 3.20+
* **OpenSSL** (`libssl-dev` в Ubuntu/Debian)

*(Зависимости `nlohmann/json` для парсинга манифеста и `cpp-httplib` подтягиваются автоматически через CMake `FetchContent`)*

### Команды сборки
```bash
# Release-сборка со всеми включенными модулями
cmake -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_METRICS=ON \
  -DENABLE_LOGS=ON \
  -DENABLE_TRACES=OFF

cmake --build build -j$(nproc)
```

Для разработки и отлова утечек памяти доступна Debug-сборка с `AddressSanitizer` и `UndefinedBehaviorSanitizer`:
```bash
cmake -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j$(nproc)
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

## 📄 Пример конфигурации в репозитории

### 1. Индексный файл `manifest.json`
Описывает доступные `.alloy` файлы и правила их сопоставления с тегами агента:

```json
{
  "poll_interval_sec": 20,
  "configs": [
    {
      "file": "linux-base.alloy",
      "tags": ["LINUX"],
      "match": "all",
      "priority": 10,
      "sha256": "e3b0c44298fc1c149afbf4c8996fb924"
    },
    {
      "file": "docker-logs.alloy",
      "tags": ["LINUX", "DOCKER"],
      "match": "all",
      "priority": 20,
      "sha256": "8f434346648f6b96df89dda901c5176b"
    }
  ]
}
```

### 2. Базовый конфиг метрик (`linux-base.alloy`)
```hcl
prometheus.exporter.unix "node" { }

prometheus.scrape "system" {
  targets         = prometheus.exporter.unix.node.targets
  forward_to      = [prometheus.remote_write.default.receiver]
  scrape_interval = "15s"
}

prometheus.remote_write "default" {
  endpoint {
    url = "http://victoria-metrics:8428/api/v1/write"
  }
}
```

### 3. Модуль логов для контейнеров (`docker-logs.alloy`)
Подключится автоматически только на хостах с тегами `LINUX` и `DOCKER`, запустив `LogsModule`:

```hcl
local.file_match "containers" {
  path_targets = [{"__path__" = "/var/lib/docker/containers/*/*-json.log"}]
}

loki.source.file "docker" {
  targets    = local.file_match.containers.targets
  forward_to = [loki.write.default.receiver]
}

loki.write "default" {
endpoint {
url = "http://loki:3100/loki/api/v1/push"
}
}
```
