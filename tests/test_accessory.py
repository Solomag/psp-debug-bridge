"""Static checks for the accessory step-aside (Go!Cam): python -I -X utf8 -m unittest discover tests
The C itself is built with build.sh (WSL); behaviour on a PSP is not covered here."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HDR = (ROOT / "plugin/common/rc_protocol.h").read_text("utf-8")
LINK = (ROOT / "plugin/kernel/usb_link.c").read_text("utf-8")


class Accessory(unittest.TestCase):
    def test_state_name_matches_enum(self):
        enum = re.search(r"enum \{(.*?)\};", HDR[HDR.index("who has the USB port"):], re.S).group(1)
        ids = re.findall(r"^\s*(RC_USBST_\w+),", enum, re.M)
        names = re.search(r"n\[\] = \{(.*?)\}", HDR, re.S).group(1)
        names = re.findall(r'"([^"]+)"', names)
        self.assertEqual(len(ids), len(names))
        self.assertEqual(names[ids.index("RC_USBST_ACCESSORY")], "accessory")
        self.assertLess(len(ids), 16)               # the status field is 4 bits

    def test_modules_and_order(self):
        for m in ("sceUSB_Acc_Driver", "sceUSBCam_Driver"):
            self.assertIn(f'"{m}"', LINK)
        # the accessory branch runs before the XMB "USB Connection" logic and releases the port
        a = LINK.index("if (usb_accessory()) {")
        self.assertLess(a, LINK.index("if (s_kept && !xmb_screen())"))
        self.assertIn("usb_link_down();", LINK[a:a + 400])
        self.assertIn("continue;", LINK[a:a + 500])
        self.assertIn("usb_link_up()", LINK[LINK.index("if (s_aside == RC_USBST_ACCESSORY)"):][:300])

    def test_serve_leaves_on_accessory(self):
        self.assertIn("return usb_accessory() ||", LINK)     # xmb_conn() makes rx_fill return


if __name__ == "__main__":
    unittest.main()
