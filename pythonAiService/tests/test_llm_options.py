from types import SimpleNamespace
import unittest

from llm_options import completion_options


class LlmOptionsTest(unittest.TestCase):
    def test_official_deepseek_defaults_to_interactive_non_thinking(self):
        for model in ('deepseek-v4-pro', 'deepseek-flash'):
            with self.subTest(model=model):
                config = SimpleNamespace(llm_base_url='https://api.deepseek.com/v1', llm_model=model)
                self.assertEqual(completion_options(config), {'thinking': {'type': 'disabled'}})
                config.llm_thinking_enabled = True
                self.assertEqual(completion_options(config), {'thinking': {'type': 'enabled'}})

    def test_other_compatible_apis_and_legacy_models_keep_original_payload(self):
        for base, model in (('https://model.test', 'deepseek-v4-pro'),
                            ('https://api.deepseek.com.invalid', 'deepseek-v4-pro'),
                            ('https://api.deepseek.com', 'deepseek-chat')):
            with self.subTest(base=base, model=model):
                config = SimpleNamespace(llm_base_url=base, llm_model=model, llm_thinking_enabled=False)
                self.assertEqual(completion_options(config), {})
