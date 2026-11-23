#!/usr/bin/env bash
# 证书监控(每日 cron,安排在 genSSL 之后半小时,如 02:30):
#   1) 检查磁盘主证书剩余天数,按阈值逐级告警(syslog + 日志文件);
#   2) 校验 Artalk / GoatCounter 实际"在服"证书是否与磁盘一致,
#      陈旧(进程未重载新证书)则自动重启对应 systemd 服务;
#   3) 主站 :443 在服证书陈旧只告警不重启(BlogServer 非 systemd
#      管理,重启等于停机,由 genSSL 流程或人工负责)。
# 用法: cert_watchdog.sh [资源路径,默认 /root/BlogServer/Server/resources]
set -uo pipefail

RES_DIR="${1:-/root/BlogServer/Server/resources}"
CERTDIR="$RES_DIR/SSL"
DOMAIN="${DOMAIN:-feiqi3.cn}"
LOG_FILE="/var/log/cert_watchdog.log"
WARN_DAYS=14
CRIT_DAYS=7

ts() { date '+%F %T'; }
say() { echo "[$(ts)] $*" >> "$LOG_FILE"; }
alert() { # $1: warning|crit  $2: message
  logger -t cert-watchdog -p "daemon.$1" "$2"
  say "[$1] $2"
}

# 返回 pem 文件 notAfter 的 epoch 秒
cert_end_epoch() {
  local d
  d=$(openssl x509 -in "$1" -noout -enddate 2>/dev/null | cut -d= -f2)
  [ -n "$d" ] || return 1
  date -d "$d" +%s
}

# 返回端口实际在服证书 notAfter 的 epoch 秒(SNI=$DOMAIN)
served_end_epoch() {
  local d
  d=$({ echo | openssl s_client -connect "127.0.0.1:$1" -servername "$DOMAIN" 2>/dev/null; } \
      | openssl x509 -noout -enddate 2>/dev/null | cut -d= -f2)
  [ -n "$d" ] || return 1
  date -d "$d" +%s
}

touch "$LOG_FILE"
say "===== watchdog 开始 ====="

DISK_END=$(cert_end_epoch "$CERTDIR/cert.pem" || true)
if [ -z "$DISK_END" ]; then
  alert crit "磁盘证书 $CERTDIR/cert.pem 无法解析(缺失或损坏),请人工检查"
  exit 1
fi
DAYS_LEFT=$(( (DISK_END - $(date +%s)) / 86400 ))
say "磁盘证书剩余 ${DAYS_LEFT} 天"

if [ "$DAYS_LEFT" -le 0 ]; then
  alert crit "证书已过期 $(( -DAYS_LEFT )) 天!每日 genSSL 续期持续失败,站点正逐步不可用,请立即人工介入(看 /var/log/renew_ssl.log)"
elif [ "$DAYS_LEFT" -le "$CRIT_DAYS" ]; then
  alert warning "证书仅剩 ${DAYS_LEFT} 天(<=${CRIT_DAYS}),续期疑似失败,请检查 /var/log/renew_ssl.log"
elif [ "$DAYS_LEFT" -le "$WARN_DAYS" ]; then
  alert warning "证书仅剩 ${DAYS_LEFT} 天,持续观察中"
fi

# 在服证书一致性检查:systemd 服务可安全自动重启
check_systemd_service() { # $1: port  $2: service name
  local srv_end
  if ! srv_end=$(served_end_epoch "$1"); then
    alert warning "$2(:$1) TLS 探测失败,服务可能挂了,请人工检查"
    return
  fi
  if [ "$srv_end" != "$DISK_END" ]; then
    alert warning "$2(:$1) 在服证书与磁盘不一致(进程未重载新证书),自动重启 $2"
    if systemctl restart "$2" >>"$LOG_FILE" 2>&1; then
      say "$2 已重启"
    else
      alert warning "$2 重启失败,请人工检查"
    fi
  else
    say "$2(:$1) 在服证书与磁盘一致"
  fi
}
check_systemd_service 23366 artalk
check_systemd_service 23367 goatcounter

# 主站 443(BlogServer):只告警,不自动重启
MAIN_END=$(served_end_epoch 443 || true)
if [ -z "$MAIN_END" ]; then
  alert crit "主站 :443 TLS 探测失败,BlogServer 可能没在运行!"
elif [ "$MAIN_END" != "$DISK_END" ]; then
  alert crit "主站 :443 在服证书陈旧(genSSL 的重启步骤可能失败),需人工重启 BlogServer"
else
  say "主站 :443 在服证书与磁盘一致"
fi

say "===== watchdog 完成 ====="
