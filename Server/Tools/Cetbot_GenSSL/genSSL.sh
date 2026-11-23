#!/usr/bin/env bash
set -euo pipefail

# —————————————————————————
# 检查参数
# —————————————————————————
if [ $# -ne 2 ]; then
  echo "用法: $0 <服务器资源路径，例如 BlogServer\Server\resources> $1 <服务器二进制路径，例如 BlogServer\build\release\server>"
  exit 1
fi

# —————————————————————————
# 配置区
# —————————————————————————
# Webroot 验证目录
WEBROOT="$1/temp/certbot"
# 证书存放目录
CERTDIR="$1/SSL"
# 域名列表（用空格分隔）
DOMAINS=(feiqi3.cn www.feiqi3.cn)
# 联系邮箱
EMAIL="zjgtzn@outlook.com"

SERVER_EXEC="$2"

SHUTDOWN_URL="http://localhost/shutdown"
# 构建 -d 参数
DOMAIN_FLAGS=()
for d in "${DOMAINS[@]}"; do
  DOMAIN_FLAGS+=("-d" "$d")
done



# —————————————————————————
# 到期窗口检查(配合每日 cron:剩余天数充足时直接跳过,
# 不触发 certbot 也不重启任何服务,消除"单次失败即过期"的脆弱性)
# —————————————————————————
RENEW_BEFORE_DAYS=21
if [ -f "$CERTDIR/cert.pem" ]; then
  END_DATE=$(openssl x509 -in "$CERTDIR/cert.pem" -noout -enddate | cut -d= -f2)
  DAYS_LEFT=$(( ( $(date -d "$END_DATE" +%s) - $(date +%s) ) / 86400 ))
else
  DAYS_LEFT=0
fi
if [ "$DAYS_LEFT" -gt "$RENEW_BEFORE_DAYS" ]; then
  echo "[$(date '+%F %T')] 证书剩余 ${DAYS_LEFT} 天(>${RENEW_BEFORE_DAYS}),无需续期,退出"
  exit 0
fi
echo "[$(date '+%F %T')] 证书剩余 ${DAYS_LEFT} 天,进入续期窗口,开始续期..."

# —————————————————————————
# 执行更新
# —————————————————————————
certbot certonly \
  --webroot \
  --webroot-path "$WEBROOT" \
  "${DOMAIN_FLAGS[@]}" \
  --email "$EMAIL" \
  --agree-tos \
  --non-interactive \
  --config-dir "$CERTDIR/config" \
  --work-dir "$CERTDIR/work" \
  --logs-dir "$CERTDIR/logs" \
  --force-renewal

echo "[$(date '+%F %T')] 证书已更新，包含域名：${DOMAINS[*]}"
echo "证书路径：$CERTDIR/config/live/${DOMAINS[0]}/"
if curl --silent --show-error --fail "$SHUTDOWN_URL"; then
  echo "[$(date '+%F %T')] 成功发送关机请求"
else
  echo "[$(date '+%F %T')] 发送关机请求失败"
fi

echo "[$(date '+%F %T')] 等待 30 秒服务器关机"
sleep 30

cp "$CERTDIR/config/live/${DOMAINS[0]}/fullchain.pem" "$CERTDIR/cert.pem"
cp "$CERTDIR/config/live/${DOMAINS[0]}/privkey.pem"   "$CERTDIR/private.pem"

# —————————————————————————
# 等待 一段时间后 重新启动服务器
# —————————————————————————
echo "[$(date '+%F %T')] 等待 90 秒后启动：$SERVER_EXEC"
sleep 90

echo "[$(date '+%F %T')] 启动服务器：$SERVER_EXEC"
cd "$(dirname "$SERVER_EXEC")"
nohup ./Server >> /var/log/blogserver.log 2>&1 &

sleep 2
if pgrep -x Server >/dev/null; then
  echo "[$(date '+%F %T')] 服务器已启动"
else
  echo "[$(date '+%F %T')] [ERROR] 服务器未启动，请手动检查!"
fi

# -------------------------
# GoatCounter 证书同步（安装后生效，未安装则跳过）
# -------------------------
if [ -x /opt/goatcounter/goatcounter ] && [ -f "$CERTDIR/private.pem" ]; then
  echo "[$(date '+%F %T')] 同步证书到 GoatCounter..."
  mkdir -p /opt/goatcounter/ssl
  cp "$CERTDIR/cert.pem"    /opt/goatcounter/ssl/cert.pem
  cp "$CERTDIR/private.pem" /opt/goatcounter/ssl/private.pem
  chmod 600 /opt/goatcounter/ssl/private.pem
  # GC 的 -tls file 只接受 单证书+key 的合并文件（拒绝多证书 fullchain）
  awk '/BEGIN CERT/{n++} n==1' "$CERTDIR/cert.pem" > /opt/goatcounter/ssl/combined.pem
  cat  "$CERTDIR/private.pem" >> /opt/goatcounter/ssl/combined.pem
  chmod 600 /opt/goatcounter/ssl/combined.pem
  systemctl reload goatcounter 2>/dev/null || systemctl restart goatcounter
  echo "[$(date '+%F %T')] GoatCounter 证书已同步并重载"
else
  echo "[$(date '+%F %T')] GoatCounter 未安装，跳过证书同步"
fi

# -------------------------
# Artalk 证书同步(artalk.yml 的 cert_path/key_path 直接指向
# $CERTDIR,上面的 cp 已更新磁盘文件,重启进程即可加载新证书)
# -------------------------
if [ -x /opt/artalk/artalk ]; then
  echo "[$(date '+%F %T')] 重启 Artalk 以加载新证书..."
  if systemctl restart artalk; then
    echo "[$(date '+%F %T')] Artalk 已重启"
  else
    echo "[$(date '+%F %T')] [ERROR] Artalk 重启失败，请手动检查!"
  fi
else
  echo "[$(date '+%F %T')] Artalk 未安装，跳过证书同步"
fi
