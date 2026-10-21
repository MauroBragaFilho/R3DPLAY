@echo off

rem Get sunshine root directory
for %%I in ("%~dp0\..") do set "ROOT_DIR=%%~fI"

set RULE_NAME=Apollo
set PROGRAM_BIN="%ROOT_DIR%\sunshine.exe"

rem Add the rule
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=tcp program=%PROGRAM_BIN% enable=yes
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=udp program=%PROGRAM_BIN% enable=yes

rem R3D PLAY: transmissao para o PSP (UDP 48100). Restrita a rede privada e a sub-rede local. Observacao honesta: a regra geral acima
rem (todas as portas UDP do sunshine.exe) ja permite o trafego, entao esta regra so documenta a porta e vale se a geral for removida.
rem Se mudar psp_port no sunshine.conf, a regra geral continua valendo; esta nao.
netsh advfirewall firewall add rule name="R3D PLAY PSP" dir=in action=allow protocol=udp localport=48100 profile=private remoteip=localsubnet program=%PROGRAM_BIN% enable=yes
