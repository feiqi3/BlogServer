#!/bin/sh
# renew pic.feiqi3.cn cert + upload to qiniu (runs from cron, cwd not guaranteed)
cd "$(dirname "$0")" || exit 1
exec python3 auto_cert.py pic.feiqi3.cn
