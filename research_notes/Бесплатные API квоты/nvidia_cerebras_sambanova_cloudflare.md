# Бесплатные API-квоты NVIDIA, Cerebras, SambaNova и Cloudflare

Проверено по официальным источникам на 2026-12-06.

## NVIDIA NIM

### Takeaway
NVIDIA предлагает бесплатные serverless API для разработки, но проверенные публичные страницы не раскрывают размер и характер квоты. Поэтому наличие именно **возобновляемого** free tier, а не ограниченного пула кредитов, не подтверждено — [NVIDIA Build](https://build.nvidia.com/settings/api-keys).

### Cited Findings
- Ключ создаётся после входа на странице [API Keys](https://build.nvidia.com/settings/api-keys); при входе пользователь присоединяется к NVIDIA Developer Program и принимает Technology Access Terms of Use — [NVIDIA Build](https://build.nvidia.com/settings/api-keys).
- Схема начала работы на официальном сайте: создать и верифицировать аккаунт, затем сгенерировать API key — [NVIDIA Build](https://build.nvidia.com/).
- На проверенных официальных публичных страницах нет актуальной таблицы RPM/TPD или количества кредитов; числа из форумов и старых руководств здесь не используются — [NVIDIA Build](https://build.nvidia.com/settings/api-keys).

### Inferences
- Для долговременного бесплатного подключения NVIDIA нельзя считать проверенным вариантом до проверки квоты в своём аккаунте.

### Gaps
- Не найдена публичная официальная live-страница лимитов; актуальные RPM, кредиты и их возобновляемость не верифицированы.
- Публичная страница требует верификацию аккаунта, но не уточняет её способ. Обязательность SMS/телефона для всех новых аккаунтов официальной документацией не подтверждена; свежие сообщения на форуме описывают телефонную проверку, но являются пользовательскими репортами, а не нормативным документом — [NVIDIA Developer Forums](https://forums.developer.nvidia.com/t/nvidia-nim-account-verification-bangladesh/391184).
- Требования банковской карты или депозита в проверенной публичной документации не указаны; не верифицированы.

## Cerebras Inference

### Takeaway
Постоянного бесплатного тарифа **нет**. Новый аккаунт получает одноразовые $5 после добавления проверенного платёжного метода; кредиты действуют 30 дней, после их расходования или истечения API останавливается до покупки Pay as You Go — [Rate limits](https://inference-docs.cerebras.ai/support/rate-limits), [Pricing](https://inference-docs.cerebras.ai/support/pricing).

### Cited Findings
- Нужны регистрация/вход в Cloud Console и проверенный платёжный метод: без него Playground и API неактивны. Автоматического списания или перехода на платный тариф нет; авансовый депозит не требуется, покупка дополнительных кредитов — отдельное действие — [Rate limits](https://inference-docs.cerebras.ai/support/rate-limits), [Pricing](https://inference-docs.cerebras.ai/support/pricing).
- API key создаётся в **Cloud Console → API Keys** — [Quickstart](https://inference-docs.cerebras.ai/quickstart).
- Trial-лимиты `gpt-oss-120b`: 5 RPM, 30K uncached TPM, 90K total TPM, 1M TPH и 1M TPD. Для `qwen-3.8-27b`: 300 RPM, 150K uncached TPM, 750K total TPM; часового и дневного токен-лимита нет — [Rate limits](https://inference-docs.cerebras.ai/support/rate-limits).
- Лимиты применяются на уровне организации и зависят от модели; точные значения для конкретной организации доступны в **Cloud Console → Limits** и могут отличаться от общей таблицы — [Rate limits](https://inference-docs.cerebras.ai/support/rate-limits).

### Inferences
- Cerebras подходит для краткой проверки интеграции, но не как возобновляемый бесплатный backend для Free Claude Code или OmniRoute.

### Gaps
- Телефонная верификация в проверенных Quickstart, Pricing и Rate limits не упомянута; обязательность не верифицирована.

## SambaNova Cloud

### Takeaway
Есть подтверждённый Free Tier без привязанного платёжного метода, с возобновляемыми суточными лимитами. Для текущих моделей в таблице бесплатный лимит невелик: 20 запросов в день на модель — [Rate limits](https://docs.sambanova.ai/docs/en/models/rate-limits).

### Cited Findings
- **Free Tier** применяется, если к аккаунту не привязан платёжный метод; после его привязки включается Developer Tier. Следовательно, карта и депозит для Free Tier не нужны — [Rate limits](https://docs.sambanova.ai/docs/en/models/rate-limits).
- Требуется SambaCloud-аккаунт. Ключ создаётся в разделе **API** портала SambaCloud; доступно до 25 ключей. Base URL для OpenAI-совместимого клиента: `https://api.sambanova.ai/v1` — [Quickstart](https://docs.sambanova.ai/docs/en/get-started/quickstart), [API Keys and URLs](https://docs.sambanova.ai/docs/en/get-started/api-keys-urls).
- Free Tier для `gpt-oss-120b` и `gemma-4-31B-it`: **20 RPM, 20 RPD и 200 000 TPD на каждую модель** — [Rate limits](https://docs.sambanova.ai/docs/en/models/rate-limits).
- Все модели SambaCloud сейчас обозначены как Preview: только для оценки и экспериментов, с ограниченной ёмкостью и возможностью удаления в короткий срок — [Rate limits](https://docs.sambanova.ai/docs/en/models/rate-limits).

### Inferences
- Это реальный вариант для нечастых бесплатных запросов, но 20 RPD быстро ограничит интерактивную работу coding-агента.

### Gaps
- Телефонная верификация в проверенной документации регистрации не описана; обязательность не верифицирована.
- В актуальной таблице Free Tier приведены только две модели; квоты других моделей из Quickstart в ней не указаны — [Rate limits](https://docs.sambanova.ai/docs/en/models/rate-limits).

## Cloudflare Workers AI

### Takeaway
Есть возобновляемая бесплатная квота **10 000 Neurons в день**, а не фиксированное число токенов. Для REST API нужны и API token, и Account ID — [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/), [REST API](https://developers.cloudflare.com/workers-ai/get-started/rest-api/).

### Cited Findings
- Workers Free включает 10 000 Neurons ежедневно без платы; лимит сбрасывается в 00:00 UTC. Для превышения квоты нужен Workers Paid, а некоторые перечисленные на странице модели требуют платного billing даже в пределах квоты — [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/).
- Neurons отражают вычислительную стоимость запроса; соотношение Neurons и входных/выходных токенов различается по моделям, поэтому универсальный эквивалент квоты в токенах отсутствует — [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/).
- Для Text Generation стандартный лимит — 300 RPM, если модель не требует Workers Paid. Для paid-only моделей: 20 RPM при обычной оплате или 50 RPM при prepaid AI Gateway credits — [Limits](https://developers.cloudflare.com/workers-ai/platform/limits/).
- Нужна регистрация Cloudflare-аккаунта. В dashboard: **Workers AI → Use REST API → Create a Workers AI API Token**; там же скопировать **Account ID**. Account ID подставляется в URL запроса, token — в `Authorization: Bearer ...` — [REST API](https://developers.cloudflare.com/workers-ai/get-started/rest-api/).
- Для моделей, доступных на Workers Free, платный план не требуется; отдельные модели требуют Workers Paid либо предоплаченных AI Gateway credits — [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/).

### Inferences
- Для бесплатного подключения нужно передать в клиент два реквизита вместо одного ключа: token и Account ID. Токен-эквивалент дневной квоты следует считать отдельно для выбранной модели по таблице pricing.

### Gaps
- Телефонная верификация в официальном REST API quickstart не упомянута; обязательность не верифицирована.
- Документация не заявляет отдельный авансовый депозит для Workers Free; для paid-only моделей возможна предоплата AI Gateway credits, но это не условие базового Free Tier — [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/).
