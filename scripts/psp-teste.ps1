<#
.SYNOPSIS
  Roda o R3D PLAY (build da branch psp-stream) em modo ISOLADO só para o PSP, sem mexer no R3D PLAY instalado.

.DESCRIPTION
  Usa psp_only = enabled: sem Moonlight (HTTP/RTSP), sem NVIDIA (nvprefs), sem display_device, sem tela virtual de sondagem, sem tray,
  sem mDNS/UPnP. Configuração, estado, log e lista de apps ficam em %LOCALAPPDATA%\R3DPLAY-PSP-teste (nada em Program Files).
  Apps de teste inofensivos: Bloco de Notas e Calculadora. O serviço instalado (ApolloService) continua rodando normalmente.

  -Local   escuta só em 127.0.0.1 (para o PPSSPP no mesmo PC; não gera aviso do firewall)
  (padrão) escuta em todas as interfaces (para o PSP de verdade; o Windows pode perguntar sobre o firewall: aceite só em "rede privada")
  -Pin     4 números. Sem -Pin: -Local usa 0000; fora do -Local é sorteado um PIN novo a cada execução (aparece na tela; digite-o no PSP).

  Ctrl+C encerra. O servidor só aceita um PSP por vez.
#>
param(
  [switch]$Local,
  [string]$Pin = '',
  [int]$Port = 48100,
  [int]$Seconds = 0
)
$ErrorActionPreference = 'Stop'
if (Test-Path (Join-Path $PSScriptRoot 'sunshine.exe')) {   # pacote de entrega: sunshine.exe e assets\ ao lado do script
  $root = $PSScriptRoot; $exe = Join-Path $root 'sunshine.exe'; $wd = $root
} else {
  $root = Split-Path -Parent $PSScriptRoot
  $exe = Join-Path $root 'build\sunshine.exe';   if (-not (Test-Path $exe)) { throw "build\sunshine.exe nao encontrado: compile a branch psp-stream primeiro (scripts\build-windows.sh)" }
}

$dir = Join-Path $env:LOCALAPPDATA 'R3DPLAY-PSP-teste'
New-Item -ItemType Directory -Force $dir | Out-Null
$bind = if ($Local) { '127.0.0.1' } else { '0.0.0.0' }
if ($Pin -notmatch '^\d{4}$') {
  if ($Pin -ne '') { throw "-Pin deve ter exatamente 4 numeros" }
  if ($Local) { $Pin = '0000' }
  else {
    # PIN sorteado (nunca 0000): a rede inteira alcanca a porta, entao o padrao NAO pode ser "sem PIN"
    $b = New-Object byte[] 4; [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($b)
    $Pin = ('{0:D4}' -f ([BitConverter]::ToUInt32($b, 0) % 9999 + 1))
  }
}

@'
{
  "env": {},
  "apps": [
    { "name": "Bloco de Notas (teste PSP)", "cmd": "notepad.exe", "elevated": "false", "virtual-display": "false", "auto-detach": "true", "wait-all": "true", "exit-timeout": "5" },
    { "name": "Calculadora (teste PSP)", "cmd": "calc.exe", "elevated": "false", "virtual-display": "false", "auto-detach": "true", "wait-all": "true", "exit-timeout": "5" }
  ]
}
'@ | Set-Content -Encoding UTF8 (Join-Path $dir 'apps.json')

$fwd = $dir -replace '\\', '/'
@"
psp_only = enabled
psp_stream = enabled
psp_port = $Port
psp_pin = $Pin
psp_bind = $bind
file_apps = $fwd/apps.json
file_state = $fwd/sunshine_state.json
log_path = $fwd/sunshine.log
system_tray = disabled
enable_discovery = disabled
min_log_level = info
"@ | Set-Content -Encoding ASCII (Join-Path $dir 'sunshine.conf')

# DLLs do MSYS2 so para este processo (nada de PATH permanente)
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
$ips = (Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress -notlike '127.*' -and $_.IPAddress -notlike '169.254.*' }).IPAddress -join ', '
Write-Host "Servidor PSP: UDP $Port (escuta em $bind), IP(s) deste PC: $ips" -ForegroundColor Cyan
Write-Host "PIN para digitar no PSP: $Pin" -ForegroundColor Yellow
Write-Host "Pasta de teste: $dir   (log: sunshine.log). Ctrl+C para encerrar." -ForegroundColor Cyan
# o exe precisa rodar a partir da pasta build (usa assets\ relativos); os arquivos criados ficam em build\config (ignorado pelo git)
if ($Seconds -gt 0) {
  $p = Start-Process -FilePath $exe -ArgumentList ('"' + (Join-Path $dir 'sunshine.conf') + '"') -WorkingDirectory $wd -PassThru -WindowStyle Hidden
  Start-Sleep -Seconds $Seconds
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
} else {
  Push-Location $wd
  try { & $exe (Join-Path $dir 'sunshine.conf') } finally { Pop-Location }
}
