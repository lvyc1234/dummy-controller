/* REF-Controller, STM32F405RG, 8 MHz HSE, 3.3 V. No CAN, PWM or motor IO. */
#include "boot.h"
#include "ref_boot.h"
#include "rx.h"
#include "stm32f4xx_hal.h"
#include <string.h>

static rx_t uart_rx;
static boot_t boot;

void Error_Handler(void) {
    __disable_irq();
    NVIC_SystemReset();
    for (;;) {}
}

static void watchdog_start(void) {
    RCC->CSR|=RCC_CSR_LSION;
    while (!(RCC->CSR & RCC_CSR_LSIRDY)) {}
    IWDG->KR=0xccccu;
    IWDG->KR=0x5555u;
    IWDG->PR=5;                     /* /128, 12 seconds at 32 kHz */
    IWDG->RLR=2999;
    while (IWDG->SR) {}
    ref_boot_watchdog_feed();
}

void wdg_feed(void) { ref_boot_watchdog_feed(); }
void SysTick_Handler(void) { HAL_IncTick(); }
uint32_t clock_ms(void) { return HAL_GetTick(); }

void SystemClock_Config(void) {
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    RCC_OscInitTypeDef o={
        .OscillatorType=RCC_OSCILLATORTYPE_HSE,.HSEState=RCC_HSE_ON,
        .PLL={.PLLState=RCC_PLL_ON,.PLLSource=RCC_PLLSOURCE_HSE,
              .PLLM=4,.PLLN=168,.PLLP=RCC_PLLP_DIV2,.PLLQ=7}
    };
    RCC_ClkInitTypeDef c={
        .ClockType=RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK|RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2,
        .SYSCLKSource=RCC_SYSCLKSOURCE_PLLCLK,.AHBCLKDivider=RCC_SYSCLK_DIV1,
        .APB1CLKDivider=RCC_HCLK_DIV4,.APB2CLKDivider=RCC_HCLK_DIV2
    };
    if (HAL_RCC_OscConfig(&o)!=HAL_OK || HAL_RCC_ClockConfig(&c,FLASH_LATENCY_5)!=HAL_OK)
        Error_Handler();
}

static void backup_init(void) {
    PWR->CR|=PWR_CR_DBP;
    while (!(PWR->CR & PWR_CR_DBP)) {}
    if (!(RCC->BDCR & RCC_BDCR_RTCSEL)) RCC->BDCR|=RCC_BDCR_RTCSEL_1;
    RCC->BDCR|=RCC_BDCR_RTCEN;
    __DSB();
}

const uint8_t *flash_read(uint32_t addr) { return (const uint8_t *)(uintptr_t)addr; }

bool flash_erase(unsigned sector) {
    if (sector<3 || sector>10) return false;
    FLASH_EraseInitTypeDef e={
        .TypeErase=FLASH_TYPEERASE_SECTORS,.Sector=sector,.NbSectors=1,
        .VoltageRange=FLASH_VOLTAGE_RANGE_3
    };
    wdg_feed();
    if (HAL_FLASH_Unlock()!=HAL_OK) return false;
    uint32_t error=UINT32_MAX;
    const HAL_StatusTypeDef rc=HAL_FLASHEx_Erase(&e,&error);
    HAL_FLASH_Lock();
    if (rc!=HAL_OK || error!=UINT32_MAX) return false;
    const uint32_t start=sector==3?LOG_A:(sector==4?LOG_B:LOG_END+(sector-5u)*0x20000u);
    const uint32_t end=sector==3?LOG_B:(sector==4?LOG_END:start+0x20000u);
    for (uint32_t p=start;p<end;p+=4) {
        if (*(volatile const uint32_t *)(uintptr_t)p!=UINT32_MAX) return false;
    }
    return true;
}

bool flash_write(uint32_t addr,const void *data,size_t n) {
    if (!n || addr<LOG_A || addr>=0x080e0000u || n>0x080e0000u-addr) return false;
    const uint8_t *src=data;
    if (HAL_FLASH_Unlock()!=HAL_OK) return false;
    bool ok=true;
    for (size_t i=0;i<n;) {
        const uint32_t p=addr+i;
        const size_t count=((p&3u)==0 && n-i>=4)?4:1;
        uint32_t word=0;
        memcpy(&word,src+i,count);
        const uint32_t type=count==4 ? FLASH_TYPEPROGRAM_WORD : FLASH_TYPEPROGRAM_BYTE;
        if (HAL_FLASH_Program(type,p,word)!=HAL_OK) {ok=false;break;}
        i+=count;
    }
    HAL_FLASH_Lock();
    FLASH_FlushCaches();
    return ok && !memcmp(flash_read(addr),data,n);
}

static void uart_start(void) {
    __HAL_RCC_UART4_CLK_ENABLE();
    GPIO_InitTypeDef p={.Pin=GPIO_PIN_0 | GPIO_PIN_1, .Mode=GPIO_MODE_AF_PP,
        .Pull=GPIO_PULLUP,.Speed=GPIO_SPEED_FREQ_VERY_HIGH,.Alternate=GPIO_AF8_UART4};
    HAL_GPIO_Init(GPIOA,&p);
    UART4->BRR=(42000000u+57600u)/115200u;
    UART4->CR1=USART_CR1_UE|USART_CR1_TE|USART_CR1_RE|USART_CR1_RXNEIE;
    HAL_NVIC_SetPriority(UART4_IRQn,4,0);
    HAL_NVIC_EnableIRQ(UART4_IRQn);
}

void UART4_IRQHandler(void) {
    uint32_t sr=UART4->SR;
    const uint8_t c=(uint8_t)UART4->DR;
    if (sr&(USART_SR_ORE|USART_SR_NE|USART_SR_FE|USART_SR_PE)) rx_reset(&uart_rx,true);
    else if (sr&USART_SR_RXNE) rx_push(&uart_rx,c);
}

void send_reply(unsigned port,const char *s) {
    if (port==USB_PORT) {
        usb_reply(s);
    } else {
        const uint32_t t=clock_ms();
        for (;;) {
            while (!(UART4->SR & USART_SR_TXE)) if (clock_ms()-t>=100) return;
            UART4->DR=*s?(uint8_t)*s:'\n';
            if (!*s++) return;
        }
    }
}

__attribute__((naked,noreturn)) static void enter_app(uint32_t base __attribute__((unused))) {
    __asm volatile(
        "ldr r1, [r0]     \n"
        "ldr r2, [r0, #4] \n"
        "msr msp, r1      \n"
        "cpsie i          \n"
        "bx r2            \n"
    );
}

__attribute__((noreturn)) static void jump(void) {
    const bool trial=boot.record.state==TRYING;
    const uint32_t base=APP_BASE(boot.running);
    RTC->BKP11R=boot.running;
    RTC->BKP12R=trial?boot.record.previous:boot.record.version;
    RTC->BKP13R=trial?boot.record.version:boot.record.previous;
    RTC->BKP14R=boot.record.reason;
    RTC->BKP15R=trial?1u:0u;
    RTC->BKP16R=boot.record.seq;
    RTC->BKP10R=REF_BOOT_INFO;
    __DSB();
    if (RTC->BKP10R!=REF_BOOT_INFO || RTC->BKP16R!=boot.record.seq) Error_Handler();
    if (HAL_RCC_DeInit()!=HAL_OK) Error_Handler();
    __disable_irq();
    SysTick->CTRL=0;
    SysTick->LOAD=0;
    SysTick->VAL=0;
    for (unsigned i=0;i<8;i++) {
        NVIC->ICER[i]=UINT32_MAX;
        NVIC->ICPR[i]=UINT32_MAX;
    }
    SCB->ICSR=SCB_ICSR_PENDSTCLR_Msk|SCB_ICSR_PENDSVCLR_Msk;
    SCB->VTOR=base;
    __DSB();
    __ISB();
    wdg_feed();
    enter_app(base);
}

int main(void) {
    const uint32_t flags=RCC->CSR;
    RCC->CSR|=RCC_CSR_RMVF;
    memcpy((void *)0x20000000u,flash_read(FLASH_BASE),512);
    SCB->VTOR=0x20000000u;
    __DSB();
    __ISB();
    if (*(volatile uint16_t *)FLASHSIZE_BASE!=1024 || (DBGMCU->IDCODE&0xfffu)!=0x413u)
        for (;;) {}               /* Incompatible target. Never erase or jump. */
    watchdog_start();
    HAL_Init();
    SystemClock_Config();
    backup_init();

    const uint32_t action=RTC->BKP17R, seq=RTC->BKP18R;
    const bool software=(flags&RCC_CSR_SFTRSTF) &&
        !(flags&(RCC_CSR_BORRSTF|RCC_CSR_PORRSTF|RCC_CSR_IWDGRSTF|RCC_CSR_WWDGRSTF));
    const bool valid=software && seq && RTC->BKP19R==~(action^seq);
    RTC->BKP17R=RTC->BKP18R=RTC->BKP19R=RTC->BKP10R=0;
    __DSB();
    boot_init(&boot,valid && action==REF_BOOT_CONFIRM?seq:0);
    if (valid && action==REF_BOOT_UPDATE && seq==boot.record.seq && boot.record.state==CONFIRMED)
        boot.maintenance=true;

    /* Cold/warm recovery path also works if the application cannot answer.
     * Trial and confirmation reboots skip transient USB enumeration. */
    const uint32_t window=(flags&(RCC_CSR_IWDGRSTF|RCC_CSR_WWDGRSTF))?12000u:2000u;
    if (boot.running!=SLOT_NONE && !boot.maintenance &&
        (boot.record.state==TRYING || software)) jump();

    __HAL_RCC_GPIOA_CLK_ENABLE();
    uart_start();
    usb_start();
    boot.last=clock_ms();
    while (!boot.reboot && (boot.maintenance || clock_ms()-boot.last<window)) {
        wdg_feed();
        boot_poll(&boot);
        for (unsigned i=0;i<128 && !boot.reboot;i++) {
            const int u=rx_take(&uart_rx),s=usb_next();
            if (u==-1 && s==-1) break;
            if (u!=-1) boot_receive(&boot,UART_PORT,u);
            if (s!=-1 && !boot.reboot) boot_receive(&boot,USB_PORT,s);
        }
    }
    if (boot.reboot) HAL_Delay(250);
    usb_stop();
    HAL_NVIC_DisableIRQ(UART4_IRQn);
    UART4->CR1=0;
    __HAL_RCC_UART4_FORCE_RESET();
    __HAL_RCC_UART4_RELEASE_RESET();
    __HAL_RCC_UART4_CLK_DISABLE();
    HAL_GPIO_DeInit(GPIOA,GPIO_PIN_0|GPIO_PIN_1);
    HAL_Delay(80);
    if (boot.reboot || boot.running==SLOT_NONE) NVIC_SystemReset();
    jump();
}
