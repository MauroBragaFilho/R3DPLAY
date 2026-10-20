@echo off

set RULE_NAME=Apollo

rem Delete the rule
netsh advfirewall firewall delete rule name=%RULE_NAME%

rem R3D PLAY: regra da transmissao para o PSP
netsh advfirewall firewall delete rule name="R3D PLAY PSP"
