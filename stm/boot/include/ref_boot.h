#pragma once
/* STM32F405 application / bootloader contract. No flash writes in the application.
 * The bootloader initializes LSI, RTC backup-domain access and the hardware IWDG.
 * Reserve RTC BKP10R..BKP19R exclusively for this hand-off. */
#include <stdint.h>
#include <stdbool.h>
#include "stm32f4xx.h"

#define REF_BOOT_A       0x08020000u
#define REF_BOOT_B       0x08080000u
#define REF_BOOT_INFO    0x31494652u
#define REF_BOOT_CONFIRM 0x31434F52u
#define REF_BOOT_UPDATE  0x31505552u

typedef struct {
    uint32_t slot, version, previous, reason;
    bool trial;
} ref_boot_info_t;

static inline void ref_boot_watchdog_feed(void) {
    IWDG->KR = 0xAAAAu;
}

static inline bool ref_boot_info(ref_boot_info_t *out) {
    if (!out || !(RCC->BDCR & RCC_BDCR_RTCEN) || RTC->BKP10R != REF_BOOT_INFO)
        return false;
    out->slot = RTC->BKP11R;
    out->version = RTC->BKP12R;
    out->previous = RTC->BKP13R;
    out->reason = RTC->BKP14R;
    out->trial = RTC->BKP15R == 1;
    return out->slot <= 1u && out->version != 0 && RTC->BKP15R <= 1u &&
           SCB->VTOR == (out->slot == 0u ? REF_BOOT_A : REF_BOOT_B);
}

static inline bool ref_boot_is_trial(void) {
    ref_boot_info_t info;
    return ref_boot_info(&info) && info.trial;
}

static inline void ref_boot_signal(uint32_t action) {
    __disable_irq();
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    PWR->CR |= PWR_CR_DBP;
    while (!(PWR->CR & PWR_CR_DBP)) { /* IWDG bounds this operation. */ }
    RTC->BKP18R = RTC->BKP16R;
    RTC->BKP19R = ~(action ^ RTC->BKP16R);
    RTC->BKP17R = action;
    __DSB();
    NVIC_SystemReset();
}

/* Call only after local self-test. A successful trial reboots once. */
static inline void ref_boot_confirm(void) {
    if (ref_boot_is_trial()) ref_boot_signal(REF_BOOT_CONFIRM);
}

/* Call only after the application has made all actuators safe and drained the reply. */
static inline void ref_boot_request_update(void) {
    ref_boot_info_t info;
    if (ref_boot_info(&info) && !info.trial) ref_boot_signal(REF_BOOT_UPDATE);
}
