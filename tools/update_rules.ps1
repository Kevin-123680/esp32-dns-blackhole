# Windows 版规则更新: 拉秋风规则 -> 合并 base.txt -> 重建 rules.bin
# 用法: powershell -ExecutionPolicy Bypass -File tools\update_rules.ps1
#       (在工程根目录执行)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$url = 'https://raw.githubusercontent.com/TG-Twilight/AWAvenue-Ads-Rule/main/Filters/AWAvenue-Ads-Rule-Dnsmasq.conf'
$tmp = Join-Path $env:TEMP 'awa-rules.conf'

Write-Host "pull $url"
# 国内直连 raw.githubusercontent 常被拒, 失败就换镜像
$mirrors = @(
	$url,
	"https://gh-proxy.com/$url",
	"https://ghfast.top/$url"
)
$ok = $false
foreach ($u in $mirrors) {
	try {
		& curl.exe -sSL --retry 2 --max-time 120 -o $tmp $u
		if ((Test-Path $tmp) -and ((Get-Item $tmp).Length -gt 1000)) { $ok = $true; break }
	} catch { }
}
if (-not $ok) { throw '规则下载失败, 三个源都不通' }

Get-Content $tmp -TotalCount 6

$py = 'python'

& $py tools\mkrule.py --allow tools\allow.txt --dnsmasq $tmp --merge tools\base.txt data\rules.txt data\rules.bin
if ($LASTEXITCODE -ne 0) { throw 'mkrule.py 失败' }

Write-Host 'done. 烧规则: pio run -t uploadrules (固件/分区表变更时先 pio run -t upload)'
