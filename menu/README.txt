VitaWarm v1.1.0 Step 3 Quick Menu plugin.

Requires the already-tested kernel plugin:
  VitaWarm-v1.1.0-step1.skprx

Install the menu plugin:
  ur0:tai/VitaWarmMenu-v1.1.0-step3.suprx

The compiled RCO is embedded in the SUPRX. No separate .rco file is required.

ur0:tai/config.txt:
  *KERNEL
  ur0:tai/VitaWarm-v1.1.0-step1.skprx
  *main
  ur0:tai/VitaWarmMenu-v1.1.0-step3.suprx

The Quick Menu row is labeled "VitaWarm (2700K)". The checkbox reads and writes
the filter through vitawarmGetEnabled / vitawarmSetEnabled. VitaWarmMenu does
not touch IFTU registers directly.
