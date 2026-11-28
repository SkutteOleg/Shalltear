import unittest
from unittest import mock

import generate_notices


class ValidationLayerNoticeTest(unittest.TestCase):
	def test_notice_of_the_listed_version_is_read(self):
		with mock.patch.object(generate_notices, "android_versions", return_value=generate_notices.VALIDATION_LAYER_NOTICE_VERSION):
			text = generate_notices.validation_layer_notice()
		self.assertIn("Redistributions in binary form must reproduce", text)

	def test_notice_of_another_version_fails(self):
		with mock.patch.object(generate_notices, "android_versions", return_value="0.0.0.0"):
			with self.assertRaises(SystemExit) as raised:
				generate_notices.validation_layer_notice()
		self.assertIn("vulkan-sdk-0.0.0.0", str(raised.exception.code))


if __name__ == "__main__":
	unittest.main()
