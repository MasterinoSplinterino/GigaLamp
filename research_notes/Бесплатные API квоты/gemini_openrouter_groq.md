# Бесплатные API: Gemini, OpenRouter и Groq

Проверено по официальной документации 6 декабря 2026 г. Лимиты ниже относятся к API, а не к бесплатному веб-чату.

## Google Gemini API

### Takeaway
Есть настоящий **Free Tier** с бесплатными входными и выходными токенами для отдельных моделей, а не только пробный кредит. Оплата и пополнение для бесплатного уровня не нужны, но часть проектов или аккаунтов должна пройти проверку мобильного устройства. — [Pricing](https://ai.google.dev/gemini-api/docs/pricing), [Verification](https://ai.google.dev/gemini-api/docs/verification)

### Cited Findings
- **Где взять ключ:** войти с Google-аккаунтом в [Google AI Studio → API Keys](https://aistudio.google.com/apikey). Новому пользователю после принятия условий AI Studio автоматически создаёт проект и ключ; с 28 мая 2026 г. новые ключи AI Studio создаются как authorization keys. — [Using Gemini API keys](https://ai.google.dev/gemini-api/docs/api-key#getting-started)
- **Квоты:** зависят от модели, usage tier и состояния аккаунта; применяются **к проекту, не к ключу**. Измеряются в RPM, входных TPM и RPD; дневной лимит сбрасывается в полночь по тихоокеанскому времени. Google не гарантирует указанные лимиты при нехватке ёмкости. — [Rate limits](https://ai.google.dev/gemini-api/docs/rate-limits)
- **Где смотреть точные числа:** в живой панели [AI Studio → Rate limits](https://aistudio.google.com/rate-limit?timeRange=last-28-days). Публичная страница больше не даёт единой таблицы RPM/TPM/RPD для всех обычных текстовых моделей, поэтому переносить старые числа нельзя. — [Rate limits](https://ai.google.dev/gemini-api/docs/rate-limits#current-rate-limits)
- **Регистрация и проверка телефона:** Google-аккаунт и принятие условий обязательны. На некоторых бесплатных проектах/аккаунтах требуется проверка физического Android/iPhone через QR-код; номер телефона не передаётся, SMS и звонки не используются. Это не требование для всех проектов без исключения. — [API keys](https://ai.google.dev/gemini-api/docs/api-key#getting-started), [Verification](https://ai.google.dev/gemini-api/docs/verification)
- **Карта и предоплата:** Free Tier доступен при активном проекте; billing нужен для перехода на Tier 1. Аккаунтам, использующим только бесплатные функции, не требуется переходить на Prepay; предоплата нужна лишь там, где её запрашивает настройка платного уровня. — [Rate limits — Usage tiers](https://ai.google.dev/gemini-api/docs/rate-limits#usage-tiers), [Billing](https://ai.google.dev/gemini-api/docs/billing)
- **Официально бесплатные примеры:** `gemini-4-hydrogen` и `gemini-3.8-flash` — в режиме Standard входные и выходные токены помечены «Free of charge». На Free Tier содержимое может использоваться Google для улучшения продуктов. — [Gemini 4 Hydrogen](https://ai.google.dev/gemini-api/docs/pricing#gemini-4-hydrogen), [Gemini 3.8 Flash](https://ai.google.dev/gemini-api/docs/pricing#gemini-3.8-flash)

### Inferences
- Для Free Claude Code или OmniRoute разумно начать с `gemini-4-hydrogen` либо `gemini-3.8-flash`, но перед настройкой проверить фактическую квоту конкретного проекта в AI Studio.

### Gaps
- Точные бесплатные RPM/TPM/RPD для `gemini-4-hydrogen` и `gemini-3.8-flash` без входа в конкретный аккаунт **не подтверждены**: официальная документация отправляет смотреть их в AI Studio.

## OpenRouter

### Takeaway
Есть постоянно документированные бесплатные модели и универсальный маршрут `openrouter/free`; покупка кредитов для них не обязательна. Без покупок действует небольшой общий лимит бесплатных запросов. — [Free Models Router](https://openrouter.ai/docs/guides/routing/routers/free-router), [Limits](https://openrouter.ai/docs/api/reference/limits)

### Cited Findings
- **Где взять ключ:** зарегистрировать аккаунт и создать ключ на странице [OpenRouter → API Keys](https://openrouter.ai/settings/keys); ключ передаётся как `Authorization: Bearer ...`. — [Authentication](https://openrouter.ai/docs/api/reference/authentication)
- **Бесплатный маршрут:** `openrouter/free` автоматически выбирает доступную бесплатную модель, подходящую под возможности запроса. Сам маршрутизатор и запросы, направленные бесплатным моделям, стоят $0; конкретная выбранная модель возвращается в поле `model` ответа. — [Free Models Router](https://openrouter.ai/docs/guides/routing/routers/free-router)
- **Лимиты для ID, оканчивающихся на `:free`:** если за всё время куплено менее 10 кредитов (включая ноль), действуют **20 запросов/мин и 50 запросов/день**; после покупки не менее 10 кредитов — **20 запросов/мин и 1000 запросов/день**. Дневной счётчик и остаток доступны через `GET /api/v1/key`. — [Limits — Free usage limits](https://openrouter.ai/docs/api/reference/limits)
- **Ограничения доступности:** набор бесплатных моделей часто меняется; возможны временная недоступность, более низкие лимиты и повышенная задержка. `openrouter/free` не позволяет заранее выбрать одну конкретную модель. — [Free Models Router — Limitations](https://openrouter.ai/docs/guides/routing/routers/free-router)
- **Регистрация и оплата:** аккаунт нужен для создания ключа. Поскольку официальная таблица прямо предусматривает уровень «менее 10 купленных кредитов», для бесплатных `:free`-запросов карта и предоплата не требуются; покупка 10 кредитов лишь повышает дневной лимит. — [Authentication](https://openrouter.ai/docs/api/reference/authentication), [Limits](https://openrouter.ai/docs/api/reference/limits)

### Inferences
- `openrouter/free` — самый устойчивый к изменениям каталога способ указать бесплатную модель в клиенте: не нужно вручную заменять исчезнувший `:free`-ID, но поведение модели может меняться от запроса к запросу.

### Gaps
- Обязательная телефонная верификация при регистрации **не подтверждена и не опровергнута** в найденных официальных публичных документах. Она может зависеть от проверок аккаунта; заранее утверждать, что телефон нужен или не нужен, нельзя.

## Groq

### Takeaway
GroqCloud имеет настоящий **Free Plan** с бесплатным доступом к перечисленным в таблице лимитов моделям; карта требуется для перехода на платный Developer tier, а не для бесплатного плана. Точные лимиты организации нужно сверять в консоли. — [Rate limits](https://console.groq.com/docs/rate-limits), [Billing FAQs](https://console.groq.com/docs/billing-faqs)

### Cited Findings
- **Где взять ключ:** войти в GroqCloud и открыть [Console → API Keys](https://console.groq.com/keys), затем создать ключ; официальный quickstart рекомендует сохранить его в `GROQ_API_KEY`. — [Quickstart](https://console.groq.com/docs/quickstart)
- **Бесплатные примеры и опубликованные ориентиры:** таблица Free Plan перечисляет `openai/gpt-oss-120b` и `openai/gpt-oss-20b`; для каждой указаны **30 RPM, 1 000 RPD, 8K TPM и 200K TPD**. Это публичная сводка, а не гарантированная квота каждого аккаунта. — [Rate limits](https://console.groq.com/docs/rate-limits), [Supported Models](https://console.groq.com/docs/models)
- **Почему нужно проверить консоль:** Groq прямо предупреждает, что в сводке возможны исключения; точные текущие лимиты организации находятся в [Settings → Limits](https://console.groq.com/settings/limits). Лимиты действуют на уровне организации, и срабатывает первый достигнутый порог RPM/RPD/TPM/TPD. — [Rate limits](https://console.groq.com/docs/rate-limits)
- **Регистрация и оплата:** для создания ключа нужен вход в аккаунт GroqCloud. Действительный способ оплаты требуется только при обновлении Free → Developer; из платного уровня можно вернуться на Free. Предоплатные кредиты для Free Plan не требуются. — [Quickstart](https://console.groq.com/docs/quickstart), [Billing FAQs](https://console.groq.com/docs/billing-faqs)
- **Статус моделей:** `openai/gpt-oss-120b` и `openai/gpt-oss-20b` указаны среди Production Models; актуальный список также возвращает endpoint `https://api.groq.com/openai/v1/models`. — [Supported Models](https://console.groq.com/docs/models)

### Inferences
- Для бесплатного подключения к кодовому агенту `openai/gpt-oss-20b` или `openai/gpt-oss-120b` официально документированы, но перед выбором следует сверить доступность и лимиты в своей организации.

### Gaps
- Обязательная телефонная верификация при создании аккаунта **не подтверждена и не опровергнута** в найденной официальной документации.
- Публичные 30 RPM / 1 000 RPD и токеновые лимиты нельзя считать гарантированными для любой организации: Groq прямо указывает на возможные исключения и требует смотреть живую страницу Limits.
