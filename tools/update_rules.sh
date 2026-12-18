#!/bin/sh
# 拉最新秋风规则, 合并自维护主域, 重建 data/rules.bin
# 用法: sh tools/update_rules.sh

set -e
cd "$(dirname "$0")/.."

URL="https://raw.githubusercontent.com/TG-Twilight/AWAvenue-Ads-Rule/main/Filters/AWAvenue-Ads-Rule-Dnsmasq.conf"
TMP="${TMPDIR:-/tmp}/awa-rules.conf"

echo "pull $URL"
curl -sSL --retry 3 -o "$TMP" "$URL"
head -6 "$TMP"

python3 tools/mkrule.py --allow tools/allow.txt --dnsmasq "$TMP" --merge tools/base.txt data/rules.txt data/rules.bin
echo "done. 烧规则: pio run -t uploadrules (固件/分区表变更时先 pio run -t upload)"
