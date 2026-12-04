from urllib.parse import urlsplit


def completion_options(config):
    if urlsplit(config.llm_base_url).hostname != 'api.deepseek.com':
        return {}
    if config.llm_model != 'deepseek-flash' and not config.llm_model.startswith('deepseek-v4-'):
        return {}
    return {'thinking': {'type': 'enabled' if getattr(config, 'llm_thinking_enabled', False) else 'disabled'}}
