import configparser
import importlib.util
from pathlib import Path
import unittest


path = Path(__file__).resolve().parents[2] / 'golangSignaling' / 'deploy' / 'linux' / 'deploy_recorder.py'
specification = importlib.util.spec_from_file_location('deploy_recorder',path)
deployment = importlib.util.module_from_spec(specification)
specification.loader.exec_module(deployment)


class DeployRecorderTest(unittest.TestCase):
    def test_preserves_private_values_comments_and_unrelated_flags(self):
        original = '; keep comment\n[database]\npassword=unit-only-not-a-real-secret%value\n[rtc]\nenabled=true\nadmission_enabled=true\nrecorder_enabled=false\napi_secret=unit-private-sentinel\n'
        updated = deployment.recorder_config(original)
        parser = configparser.ConfigParser(interpolation=None)
        parser.read_string(updated)
        self.assertTrue(parser.getboolean('rtc','recorder_enabled'))
        self.assertEqual(parser['database']['password'],'unit-only-not-a-real-secret%value')
        self.assertEqual(parser['rtc']['api_secret'],'unit-private-sentinel')
        self.assertIn('; keep comment',updated)
        self.assertEqual(updated.count('recorder_enabled='),1)
        self.assertEqual(deployment.recorder_config(updated),updated)

    def test_requires_preexisting_media_admission(self):
        for original in ('[rtc]\nenabled=false\nadmission_enabled=true\n','[rtc]\nenabled=true\nadmission_enabled=false\n','[database]\nuser=unit\n'):
            with self.subTest(original=original):
                with self.assertRaises(ValueError):
                    deployment.recorder_config(original)


if __name__ == '__main__':
    unittest.main()
