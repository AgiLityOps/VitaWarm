VitaWarm Quick Menu plugin v1.5.4

Requires the kernel plugin of the same version:
  VitaWarm-v1.5.4.skprx

Install the menu plugin:
  ur0:tai/VitaWarmMenu-v1.5.4.suprx

The compiled RCO is embedded in the SUPRX. No separate .rco file is required.

ur0:tai/config.txt:
  *KERNEL
  ur0:tai/VitaWarm-v1.5.4.skprx
  *main
  ur0:tai/VitaWarmMenu-v1.5.4.suprx

Load only one version of each plugin.

The Quick Menu shows a "VitaWarm" checkbox and a "Temp:" row with - and +
buttons. They read and change the filter through the VitaWarmKernel functions.
VitaWarmMenu does not touch display registers.

Optional log: create the folder ux0:data/VitaWarm and restart. The menu plugin
looks for the folder only during the first 30 seconds after it starts. It then
writes ux0:data/VitaWarm/vitawarm_menu_v1_5_4.txt from its own low-priority
thread, up to 16,384 bytes per start. Without the folder, nothing is written.
