@echo off

rem Get sunshine root directory
for %%I in ("%~dp0\..") do set "ROOT_DIR=%%~fI"

set RULE_NAME=Apollo
set PROGRAM_BIN="%ROOT_DIR%\sunshine.exe"

rem Add the rule
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=tcp program=%PROGRAM_BIN% enable=yes
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=udp program=%PROGRAM_BIN% enable=yes

rem R3D PLAY: transmissao para o PSP (UDP 48100, so redes PRIVADAS). A regra acima ja libera o UDP do sunshine.exe em qualquer porta;
rem esta documenta a porta e vale mesmo se a regra geral for removida. Se mudar psp_port no sunshine.conf, a regra geral continua valendo.
netsh advfirewall firewall add rule name="R3D PLAY PSP" dir=in action=allow protocol=udp localport=48100 profile=private program=%PROGRAM_BIN% enable=yes
