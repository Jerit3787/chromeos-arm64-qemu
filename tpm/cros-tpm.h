#ifndef CROS_TPM_H
#define CROS_TPM_H
#include <stddef.h>
#include <stdint.h>
/* pw-host.c: PinWeaver's storage, clock and crypto on the host. */
int pw_host_open(int state_dirfd);      /* loads or creates the device key; 0 on success */
void pw_host_power_on(void);            /* restarts PinWeaver's clock */
/* cros-tpm.c: reads one SHA-256 PCR from swtpm; 0 on success. */
int tpm_read_pcr(unsigned index, uint8_t digest[32]);
#endif
