# PlatformIO extra script: pio run -t uploadrules [--upload-port COM5]
# 把 data/rules.bin 写到 raw 分区 "rules" (偏移 0x170000, 见 partitions.csv)
import os
import subprocess
import sys

Import("env")

RULES_OFFSET = "0x170000"
RULES_PART_SIZE = 0x250000


def _port(env):
	p = env.GetProjectOption("upload_port", "") or ""
	if not p:
		p = env.subst("$UPLOAD_PORT") or ""
	if not p or p.startswith("$"):
		p = "COM5"
	return p


def _upload_rules(source, target, env):
	project_dir = env.subst("$PROJECT_DIR")
	core_dir = env.subst("$PROJECT_CORE_DIR") or os.environ.get("PLATFORMIO_CORE_DIR", "")
	py = env.subst("$PYTHONEXE") or sys.executable
	esptool = os.path.join(core_dir, "packages", "tool-esptoolpy", "esptool.py")
	bin_path = os.path.join(project_dir, "data", "rules.bin")
	port = _port(env)
	baud = env.subst("$UPLOAD_SPEED") or "921600"

	if not os.path.isfile(esptool):
		print("uploadrules: esptool not found: %s" % esptool)
		return 1
	if not os.path.isfile(bin_path):
		print("uploadrules: missing %s, run tools/mkrule.py first" % bin_path)
		return 1
	if os.path.getsize(bin_path) > RULES_PART_SIZE:
		print("uploadrules: rules.bin too big: %d > %d" % (os.path.getsize(bin_path), RULES_PART_SIZE))
		return 1

	print("uploadrules: %s -> %s @ %s (%s)" % (bin_path, RULES_OFFSET, port, baud))
	cmd = [py, esptool, "--chip", "esp32", "--port", port, "--baud", baud,
	       "write_flash", RULES_OFFSET, bin_path]
	if subprocess.call(cmd) != 0:
		print("uploadrules: FAILED")
		return 1
	print("uploadrules: OK")
	return 0


env.AddCustomTarget(
	name="uploadrules",
	dependencies=None,
	actions=[_upload_rules],
	title="Upload rules partition",
	description="Flash data/rules.bin into raw rules partition (0x170000)",
)