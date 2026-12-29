#ifndef CROS_TPM_H
#define CROS_TPM_H
#include <stddef.h>
#include <stdint.h>
/* pw-host.c: PinWeaver's storage, clock and crypto on the host. */
int pw_host_open(int state_dirfd);      /* loads or creates the device key; 0 on success */
void pw_host_power_on(void);            /* restarts PinWeaver's clock */
int pw_host_clear_requested(void);
int pw_host_request_clear(int wanted);     /* 1: at the next power-on, 0: done */
/* cros-tpm.c: reads one SHA-256 PCR from swtpm; 0 on success. */
int tpm_read_pcr(unsigned index, uint8_t digest[32]);
#endif
