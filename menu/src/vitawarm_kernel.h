#ifndef VITAWARM_KERNEL_H
#define VITAWARM_KERNEL_H

#ifdef __cplusplus
extern "C" {
#endif

int vitawarmGetEnabled(void);
int vitawarmSetEnabled(int enabled);
int vitawarmGetKelvin(void);
int vitawarmSetKelvin(int kelvin);

#ifdef __cplusplus
}
#endif

#endif
