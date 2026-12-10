# Другие практические API для LLM

## Есть ли бесплатный API у Mistral, Cohere и Hugging Face и где получить ключ?

### Takeaway
Наличие ключа само по себе не означает бесплатные запросы: из этих трёх hosted-сервисов повторяющийся бесплатный лимит для evaluation подтверждён только у Cohere.

### Cited Findings
- **Mistral La Plateforme — не бесплатный API.** Ключ можно создать в **Studio → API keys** даже в Free mode, но API-запросы в этом режиме возвращают HTTP 402 (код 2314). Для API нужно включить pay-as-you-go с предоплаченными кредитами либо перейти на план Pro, Education или Team. Бесплатный ежемесячный лимит Free mode относится к Vibe и Studio, **не к API**; это не recurring free tier и не бесплатный trial API. — [Mistral: Usage and rate limits](https://docs.mistral.ai/deployment/laplateforme/tier/)
- **Cohere — бесплатный recurring evaluation/trial-доступ.** При создании аккаунта автоматически выдаётся Trial API key; скопировать его можно в **Dashboard → API Keys**. Запросы с Trial key бесплатны, платная подписка для него не требуется, но production и коммерческое использование запрещены. — [Cohere Pricing FAQ](https://cohere.com/pricing)
- Лимит Cohere Trial — **1 000 API-вызовов в месяц**; для перечисленных Chat-моделей — **20 запросов/мин на модель**. Production key оплачивается pay-as-you-go; отдельные Evaluation keys с производственными rate limits Cohere выдаёт по обращении в sales. Таким образом, Trial — возобновляемая evaluation-квота, а не бесплатный production tier. — [Cohere: API keys and rate limits](https://docs.cohere.com/docs/rate-limits); [Cohere Pricing FAQ](https://cohere.com/pricing)
- **Hugging Face Inference Providers — токен есть, бесплатной квоты у Free-аккаунта нет.** Токен создаётся в **Settings → Access Tokens → New token**; для Inference Providers документация предписывает fine-grained token с разрешением **Make calls to Inference Providers**. — [HF: Inference Providers](https://huggingface.co/docs/inference-providers/index); [HF: User Access Tokens](https://huggingface.co/docs/hub/security-tokens)
- В таблице HF для **Free Users** указано **None**: нужно купить кредиты или перейти на PRO. PRO получает **$2/месяц**, Team/Enterprise — **$2/месяц за место**; это кредиты платной подписки на compute services, а не бесплатный tier. — [HF: Pricing and billing](https://huggingface.co/docs/inference-providers/pricing)

### Inferences
- Для бесплатного hosted-эксперимента из этой тройки практичен только Cohere Trial, и лишь для некоммерческой разработки/оценки; Mistral и HF следует считать платными при использовании API. — [Cohere](https://docs.cohere.com/docs/rate-limits); [Mistral](https://docs.mistral.ai/deployment/laplateforme/tier/); [HF](https://huggingface.co/docs/inference-providers/pricing)

### Gaps
- На проверенных официальных страницах нет явного подтверждения, что для Cohere Trial **не нужна банковская карта**; поэтому это не утверждается. Требование карты для покупки кредитов Mistral/HF также не проверялось — подтверждено лишь требование платных кредитов или платного плана.

## GitHub Models и GitHub Copilot: это один бесплатный доступ?

### Takeaway
Нет: GitHub Models уже закрыт, а Copilot — отдельный продукт с собственными Free/платными планами и ограничениями.

### Cited Findings
- **GitHub Models полностью выведен из эксплуатации 30 июля 2026 года.** Playground, каталог моделей, inference API и BYOK недоступны всем клиентам; получить действующий API key/token для прежнего бесплатного экспериментального inference API теперь нельзя. — [GitHub Docs: Prototyping with AI models](https://docs.github.com/en/github-models/use-github-models/prototyping-with-ai-models)
- GitHub прямо указывает, что Models был отдельным сервисом и не связан с Copilot. Поэтому наличие Copilot Free/Pro не восстанавливает Models API и не создаёт прежнюю квоту GitHub Models PAT. — [GitHub Docs](https://docs.github.com/en/github-models/use-github-models/prototyping-with-ai-models)
- **Copilot Free** предоставляет ограниченный бесплатный доступ к функциям Copilot, включая **2 000 code completions/месяц**; выбор моделей на Free и Student осуществляется только через auto model selection. Pro, Pro+ и Max — отдельные платные подписки с месячными AI Credits. Это доступ к поддерживаемым клиентам Copilot, а не свободный GitHub Models inference API. — [GitHub Docs: Copilot plans](https://docs.github.com/en/copilot/get-started/plans)
- В Free Claude Code поддерживается именно **GitHub Copilot**: подключение через Admin UI/OAuth, установленный Copilot CLI и аккаунт GitHub; модели и квоты зависят от подписки и политик организации. **GitHub Models в каталоге отсутствует.** — [Free Claude Code README: Provider catalog](https://github.com/alishahryar1/free-claude-code#choose-a-provider)

### Inferences
- Не следует предлагать GitHub Models как источник бесплатного API-ключа; для FCC доступна лишь отдельная интеграция Copilot с её собственными условиями. — [GitHub Models](https://docs.github.com/en/github-models/use-github-models/prototyping-with-ai-models); [FCC README](https://github.com/alishahryar1/free-claude-code#choose-a-provider)

### Gaps
- На сверённой странице не указан численный размер AI Credits для Copilot Free; устаревшие значения premium requests из сторонних подборок сюда не перенесены.

## Ollama/LM Studio и прямая поддержка в Free Claude Code или OmniRoute

### Takeaway
Локальные Ollama и LM Studio не требуют стороннего облачного API-ключа: запросы обслуживает сервер на вашей машине, расходуя её CPU/GPU, память и электроэнергию. FCC напрямую поддерживает оба локальных сервера.

### Cited Findings
- **Ollama local:** API доступен на `http://localhost:11434/api` и OpenAI-compatible — на `http://localhost:11434/v1`. Документация прямо разделяет режимы: **local requests do not** need an API key, cloud requests need one. Для локального запроса используется скачанная модель и заголовок Authorization опускается. Не смешивать с платным/квотным Ollama Cloud. — [Ollama API introduction](https://docs.ollama.com/api/introduction)
- **LM Studio local:** OpenAI-compatible server использует `http://localhost:1234/v1`; официальные Python/TS/cURL-примеры обращаются к localhost без стороннего облачного ключа. Поддерживаются Chat Completions, Responses, Embeddings и другие локальные endpoints. — [LM Studio: OpenAI-compatible endpoints](https://lmstudio.ai/docs/developer/openai-compat)
- **Free Claude Code:** официальный каталог содержит прямые записи **Mistral La Plateforme** (`MISTRAL_API_KEY`), **Hugging Face Inference Providers** (`HUGGINGFACE_API_KEY`), **Cohere** (`COHERE_API_KEY`), **LM Studio** (`LM_STUDIO_BASE_URL`) и **Ollama** (`OLLAMA_BASE_URL`). Для локальных моделей FCC рекомендует tool-capable model и достаточный контекст; значения по умолчанию — LM Studio `localhost:1234/v1`, Ollama `localhost:11434`. Поддержка интеграции не делает платный hosted API бесплатным. — [FCC README: Provider catalog and local setup](https://github.com/alishahryar1/free-claude-code#choose-a-provider)
- **OmniRoute:** README перечисляет Mistral, Cohere, HuggingFace, LM Studio и Ollama среди интеграций. Однако там же остаются утверждения «Mistral 1B tok/month», «GitHub Models free» и «HuggingFace $0.10/mo», которые противоречат актуальным официальным условиям выше; README OmniRoute нельзя использовать как подтверждение бесплатной квоты. — [OmniRoute README](https://raw.githubusercontent.com/funcodingdev/omniroute/main/README.md); [Mistral](https://docs.mistral.ai/deployment/laplateforme/tier/); [GitHub Models](https://docs.github.com/en/github-models/use-github-models/prototyping-with-ai-models); [HF](https://huggingface.co/docs/inference-providers/pricing)

### Inferences
- Для FCC/OmniRoute локальные Ollama/LM Studio устраняют счёт за hosted inference, но не делают вычисления «бесплатными» в смысле железа и энергии. Для hosted-подключений квоту нужно проверять у первичного провайдера, а не по списку шлюза. — [Ollama](https://docs.ollama.com/api/introduction); [LM Studio](https://lmstudio.ai/docs/developer/openai-compat); [FCC](https://github.com/alishahryar1/free-claude-code#choose-a-provider)

### Gaps
- Конкретные требования RAM/VRAM и скорость локальных моделей не проверялись: они зависят от выбранной модели и машины. Наличие локального ключа не требуется для показанного OpenAI-compatible сценария LM Studio, но настройки авторизации иных REST/API-режимов здесь не исследовались.
