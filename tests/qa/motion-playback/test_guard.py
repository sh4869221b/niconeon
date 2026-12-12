import unittest
from summarize import hardware_path


class HardwarePathTest(unittest.TestCase):
    def test_hardware_path(self):
        valid = {"vendor": "Intel", "renderer": "Intel UHD Graphics", "hosted": False, "audio": "wasapi"}
        self.assertTrue(hardware_path(valid))
        for override in ({"hosted": True}, {"audio": "null"}, {"renderer": "Intel WARP software"},
                         {"vendor": "Mesa", "renderer": "llvmpipe"}, {"vendor": "", "renderer": ""}):
            with self.subTest(override=override):
                self.assertFalse(hardware_path(valid | override))


if __name__ == "__main__":
    unittest.main()
