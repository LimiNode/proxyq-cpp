# ProxyQ

[English](README.md) · [API и время жизни объектов](docs/architecture.md) · [Поставщики данных](docs/providers.md) · [Интеграция с Kurlyk](docs/kurlyk.md)

ProxyQ — заголовочная библиотека C++17 для проверки сохранённого профиля прокси на разрешённой HTTP-цели. Она раздельно учитывает **фактический маршрут**, **ответ цели** и **сведения о выходном IP**. Сбой определения страны не отменяет успешное измерение отклика цели.

API пока на стадии ревью. Ядро работает без сети с транспортом приложения. Дополнительный адаптер Kurlyk 1.2.1 принимает **только локальные адреса стенда**. Kurlyk не сообщает фактический маршрут, поэтому даже после HTTP 200 адаптер возвращает `Unknown`. В оценку доступности и подтверждение IP идут только наблюдения с доказанным маршрутом `Used`.

## Локальная проверка

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix ./sdk
```

В [примере](examples/compare.cpp) два профиля поочерёдно проверяются на двух условных целях. Предпочтительный профиль зависит от цели. Пример измеряет время до первого байта HTTP-ответа (TTFB). Библиотека не переключает действующие соединения.

```cpp
#include <proxyq/proxyq.hpp>

#include <utility>

proxyq::DiagnosticReport measure(proxyq::Transport transport) {
    proxyq::ProxyService service(std::move(transport));
    proxyq::CheckPlan plan;
    plan.proxy = {"office", 1};
    plan.target = proxyq::TargetConfig{"site", "https://site.invalid/health"};
    return service.check(plan);
}
```

В примере заданы идентификатор сохранённого профиля и номер его редакции. Для цели выполняется один HEAD без обращения к поставщикам IP. Транспорт получает один `Request` и создаёт `Reply` из исходного запроса. Он связывает сетевой ответ с запросом, соблюдает срок ожидания и предел размера тела, передаёт достоверные сведения о маршруте. Учётные данные, cookie и заголовки приложения остаются у владельца транспорта. Запрос к поставщику IP не содержит адреса цели.

## Подключение через CMake

Требуется CMake 3.21 или новее. В `CMAKE_PREFIX_PATH` укажите новый каталог установки библиотеки и каталоги зависимостей.

```cmake
find_package(proxyq 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(app PRIVATE proxyq::proxyq)
```

| Возможности | Параметр сборки | Компонент и цель | Заголовок |
| --- | --- | --- | --- |
| Операции и сравнение | Всегда | `proxyq::proxyq` | `<proxyq/proxyq.hpp>` |
| Описание поставщиков и разбор JSON | `PROXYQ_BUILD_PROVIDERS=ON` | `providers`, `proxyq::providers` | `<proxyq/providers.hpp>` |
| Локальный транспорт Kurlyk | `PROXYQ_ENABLE_KURLYK=ON` | `kurlyk`, `proxyq::kurlyk` | `<proxyq/KurlykTransport.hpp>` |

Для обоих дополнительных компонентов вызовите `find_package(proxyq CONFIG REQUIRED COMPONENTS providers kurlyk)`. Цели `nlohmann_json::nlohmann_json` (3.11+) и `kurlyk::kurlyk` (1.2.1) предоставляет родительский проект или установленные пакеты. Ядру нужны только C++17 и системные потоки. Сборка не скачивает зависимости. Для сетевых тестов понадобятся Python 3 и утилита OpenSSL, которая создаёт временный сертификат стенда.

Если в том же процессе работает RateWeaver, сначала [подключите полный Kurlyk](docs/kurlyk.md#sharing-kurlyk-with-rateweaver) в родительском проекте. В примере CMake проверяет выбранную цель до сборки приложения.

## Выбор проверки

- Для проверки только цели оставьте список `providers` пустым либо задайте `provider_budget = 0`. Для получения только IP не задавайте `target` либо укажите `target_budget = 0`.
- `Single` обращается к источнику с заданным `single_provider_id` или к первому источнику. `Auto` продолжает поиск, пока не получит IP либо IP и страну, в зависимости от задания. `CrossCheck` сопоставляет ответы разных операторов в пределах одного семейства адресов. Одного достоверного источника недостаточно, результатом будет `Insufficient`.
- `check_async` возвращает номер поколения и объект ожидания. Для отмены одной серии вызовите `service.cancel(job.generation)`. Сохраните объект ожидания и получите отчёт через `job.result.get()`. Перед освобождением ресурсов адаптера вызовите `stop()` и дождитесь завершения через `wait_idle(timeout)`.

[Описание контракта](docs/architecture.md) охватывает параллельную работу, паузы, историю и сравнение. [Порядок проверок](docs/validation.md) описывает локальный стенд, перенос пакета и варианты сборки.
