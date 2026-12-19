#include "includes\stm32f10x.h"
#include "includes\rf_stm32f1_led.h"
#include "Includes\rf_stm32f1_delay.h"
#include "Includes\stm32f10x_gpio.h"
#include "Includes\stm32f10x_usart.h"
#include "Includes\stm32f10x_rcc.h"
#include "Includes\stm32f10x_can.h"

const char MyStr[8]={0x10,0x20,0x30,0x40,0x50,0x60,0x70,0x80};

#define UART_RX_BUF_SIZE 64

static volatile char uart_rx_buf[UART_RX_BUF_SIZE];
static volatile uint8_t uart_rx_len = 0;
static volatile uint8_t uart_cmd_ready = 0;
static volatile uint8_t uart_rx_overflow = 0;
static uint8_t heartbeat_enabled = 1;

/**********************************************************
 * Setup a User Push Button on Port B15
 *********************************************************/
static void button_setup(void)
{
    GPIO_InitTypeDef  GPIO_InitStructure;

	// Clock Enable
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB, ENABLE);

    // Configure as digital input
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_15;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_2MHz;
    GPIO_Init(GPIOB, &GPIO_InitStructure);
}

/*****************************************************
 * Initialize USART1: enable interrupt on reception
 * of a character
 *****************************************************/
void USART1_Init(void)
{
    /* USART configuration structure for USART1 */
    USART_InitTypeDef usart1_init_struct;
    /* Bit configuration structure for GPIOA PIN9 and PIN10 */
    GPIO_InitTypeDef gpioa_init_struct;

    /* Enable clock for USART1, AFIO and GPIOA */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | RCC_APB2Periph_AFIO |
                           RCC_APB2Periph_GPIOA, ENABLE);

    /* GPIOA PIN9 alternative function Tx */
    gpioa_init_struct.GPIO_Pin = GPIO_Pin_9;
    gpioa_init_struct.GPIO_Speed = GPIO_Speed_50MHz;
    gpioa_init_struct.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpioa_init_struct);
    /* GPIOA PIN10 alternative function Rx */
    gpioa_init_struct.GPIO_Pin = GPIO_Pin_10;
    gpioa_init_struct.GPIO_Speed = GPIO_Speed_50MHz;
    gpioa_init_struct.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpioa_init_struct);

    /* Enable USART1 */
    USART_Cmd(USART1, ENABLE);
    /* Baud rate 9600, 8-bit data, One stop bit
     * No parity, Do both Rx and Tx, No HW flow control
     */
    usart1_init_struct.USART_BaudRate = 9600;
    usart1_init_struct.USART_WordLength = USART_WordLength_8b;
    usart1_init_struct.USART_StopBits = USART_StopBits_1;
    usart1_init_struct.USART_Parity = USART_Parity_No ;
    usart1_init_struct.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    usart1_init_struct.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    /* Configure USART1 */
    USART_Init(USART1, &usart1_init_struct);
    /* Enable RXNE interrupt */
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
    /* Enable USART1 global interrupt */
    NVIC_EnableIRQ(USART1_IRQn);
}

/**********************************************************
 * USART Send a character
 *********************************************************/
void UU_PutChar(USART_TypeDef* USARTx, uint8_t ch)
{
  while(!(USARTx->SR & USART_SR_TXE));
  USARTx->DR = ch;
}

/**********************************************************
 * USART Send a string of data
 *********************************************************/
void UU_PutString(USART_TypeDef* USARTx, uint8_t * str)
{
  while(*str != 0)
  {
    UU_PutChar(USARTx, *str);
    str++;
  }
}

static void uart_puts(const char *str)
{
    while (*str != '\0')
    {
        UU_PutChar(USART1, (uint8_t)*str++);
    }
}

static void uart_put_uint(uint32_t val)
{
    char buf[10];
    uint8_t idx = 0;

    if (val == 0)
    {
        UU_PutChar(USART1, '0');
        return;
    }

    while (val > 0 && idx < sizeof(buf))
    {
        buf[idx++] = (char)('0' + (val % 10));
        val /= 10;
    }

    while (idx > 0)
    {
        UU_PutChar(USART1, (uint8_t)buf[--idx]);
    }
}

static void uart_put_hex(uint32_t val, uint8_t digits)
{
    const char hex_chars[] = "0123456789ABCDEF";
    for (int8_t shift = (int8_t)((digits - 1) * 4); shift >= 0; shift -= 4)
    {
        UU_PutChar(USART1, (uint8_t)hex_chars[(val >> shift) & 0x0F]);
    }
}

static char to_upper_ascii(char ch)
{
    if (ch >= 'a' && ch <= 'z')
    {
        return (char)(ch - ('a' - 'A'));
    }
    return ch;
}

static uint8_t str_eq_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        if (to_upper_ascii(*a) != to_upper_ascii(*b))
        {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static const char *skip_spaces(const char *p)
{
    while (*p == ' ' || *p == '\t')
    {
        p++;
    }
    return p;
}

static const char *next_token(const char *p, char *out, uint8_t max_len)
{
    uint8_t idx = 0;
    p = skip_spaces(p);
    while (*p != '\0' && *p != ' ' && *p != '\t')
    {
        if (idx < (uint8_t)(max_len - 1))
        {
            out[idx++] = *p;
        }
        p++;
    }
    out[idx] = '\0';
    return p;
}

static int8_t hex_nibble(char ch)
{
    if (ch >= '0' && ch <= '9') return (int8_t)(ch - '0');
    ch = to_upper_ascii(ch);
    if (ch >= 'A' && ch <= 'F') return (int8_t)(ch - 'A' + 10);
    return -1;
}

static uint8_t parse_hex_u32(const char *s, uint32_t *out)
{
    uint32_t val = 0;
    uint8_t digits = 0;

    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
    {
        s += 2;
    }

    while (*s != '\0')
    {
        int8_t n = hex_nibble(*s);
        if (n < 0)
        {
            return 0;
        }
        val = (val << 4) | (uint32_t)n;
        digits++;
        s++;
    }

    if (digits == 0 || digits > 8)
    {
        return 0;
    }

    *out = val;
    return 1;
}

static uint8_t led_get_state(LED_NAME led_name)
{
    if (led_name == LED_1)
    {
        return (GPIO_ReadOutputDataBit(GPIOC, GPIO_Pin_13) == Bit_RESET) ? 1 : 0;
    }
    return (GPIO_ReadOutputDataBit(GPIOB, GPIO_Pin_8) == Bit_RESET) ? 1 : 0;
}

static void send_status_line(const char *prefix)
{
    RCC_ClocksTypeDef rcc_clocks;
    RCC_GetClocksFreq(&rcc_clocks);

    uart_puts(prefix);
    uart_puts(" LED1=");
    uart_put_uint(led_get_state(LED_1));
    uart_puts(" LED2=");
    uart_put_uint(led_get_state(LED_2));
    uart_puts(" BTN=");
    uart_put_uint(GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_15));
    uart_puts(" HB=");
    uart_put_uint(heartbeat_enabled);
    uart_puts(" CAN_ERR=0x");
    uart_put_hex(CAN_GetLastErrorCode(CAN1), 2);
    uart_puts(" CAN_TEC=");
    uart_put_uint(CAN_GetLSBTransmitErrorCounter(CAN1));
    uart_puts(" CAN_REC=");
    uart_put_uint(CAN_GetReceiveErrorCounter(CAN1));
    uart_puts(" BTR=0x");
    uart_put_hex(CAN1->BTR, 8);
    uart_puts(" PCLK1=");
    uart_put_uint(rcc_clocks.PCLK1_Frequency / 1000000);
    uart_puts("M");
    uart_puts(" PA11=");
    uart_put_uint(GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_11));
    uart_puts(" PA12=");
    uart_put_uint(GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_12));
    uart_puts("\r\n");
}

static void handle_led_command(const char *args)
{
    char idx_tok[8];
    char act_tok[12];
    LED_NAME led;

    args = next_token(args, idx_tok, sizeof(idx_tok));
    next_token(args, act_tok, sizeof(act_tok));

    if (str_eq_ci(idx_tok, "1"))
    {
        led = LED_1;
    }
    else if (str_eq_ci(idx_tok, "2"))
    {
        led = LED_2;
    }
    else
    {
        uart_puts("ERR INVALID_LED\r\n");
        return;
    }

    if (str_eq_ci(act_tok, "ON"))
    {
        FM_Led_On(led);
    }
    else if (str_eq_ci(act_tok, "OFF"))
    {
        FM_Led_Off(led);
    }
    else if (str_eq_ci(act_tok, "TOGGLE"))
    {
        FM_Led_Toggle(led);
    }
    else
    {
        uart_puts("ERR INVALID_LED_ACTION\r\n");
        return;
    }

    uart_puts("OK LED");
    uart_puts(idx_tok);
    uart_puts("=");
    uart_put_uint(led_get_state(led));
    uart_puts("\r\n");
}

static void handle_can_tx_command(const char *args)
{
    char id_tok[16];
    uint32_t std_id = 0;
    CanTxMsg tx_msg = {0};
    uint8_t dlc = 0;
    uint8_t mbox;

    args = next_token(args, id_tok, sizeof(id_tok));
    if (!parse_hex_u32(id_tok, &std_id) || std_id > 0x7FFU)
    {
        uart_puts("ERR INVALID_CAN_ID\r\n");
        return;
    }

    args = skip_spaces(args);
    while (*args != '\0')
    {
        if (*args == ' ' || *args == '\t')
        {
            args++;
            continue;
        }
        if (dlc >= 8)
        {
            uart_puts("ERR CAN_DLC_GT_8\r\n");
            return;
        }
        int8_t hi = hex_nibble(args[0]);
        int8_t lo = (args[1] != '\0') ? hex_nibble(args[1]) : -1;
        if (hi < 0 || lo < 0)
        {
            uart_puts("ERR INVALID_CAN_HEX\r\n");
            return;
        }
        tx_msg.Data[dlc++] = (uint8_t)((hi << 4) | lo);
        args += 2;
    }

    tx_msg.StdId = std_id;
    tx_msg.IDE = CAN_Id_Standard;
    tx_msg.RTR = CAN_RTR_Data;
    tx_msg.DLC = dlc;

    mbox = CAN_Transmit(CAN1, &tx_msg);
    if (mbox == CAN_TxStatus_NoMailBox)
    {
        uart_puts("ERR CAN_NO_MBOX\r\n");
        return;
    }

    uart_puts("OK CAN_TX ID=0x");
    uart_put_hex(std_id, 3);
    uart_puts(" DLC=");
    uart_put_uint(dlc);
    uart_puts(" MBOX=");
    uart_put_uint(mbox);
    uart_puts("\r\n");
}

static uint8_t current_can_mode = CAN_Mode_Normal;
static void CAN1_Configuration(uint8_t mode);
void CAN_GPIO_Config(void);

static void check_and_print_can_rx(void)
{
    CanRxMsg rx_msg = {0};

    /* Auto-recover from Error-Passive state so the receiver can always ACK frames */
    if (CAN_GetReceiveErrorCounter(CAN1) >= 128)
    {
        CAN1_Configuration(current_can_mode);
    }

    while (CAN_MessagePending(CAN1, CAN_Filter_FIFO0) > 0)
    {
        CAN_Receive(CAN1, CAN_Filter_FIFO0, &rx_msg);
        uart_puts("[CAN_RX] ID=0x");
        if (rx_msg.IDE == CAN_Id_Standard)
        {
            uart_put_hex(rx_msg.StdId, 3);
            uart_puts(" (STD)");
        }
        else
        {
            uart_put_hex(rx_msg.ExtId, 8);
            uart_puts(" (EXT)");
        }
        uart_puts(" DLC=");
        uart_put_uint(rx_msg.DLC);
        uart_puts(" DATA=");
        for (uint8_t i = 0; i < rx_msg.DLC && i < 8; i++)
        {
            uart_put_hex(rx_msg.Data[i], 2);
            if (i < (rx_msg.DLC - 1))
            {
                UU_PutChar(USART1, ' ');
            }
        }
        uart_puts("\r\n");
    }
}

static void handle_can_rx_command(void)
{
    if (CAN_MessagePending(CAN1, CAN_Filter_FIFO0) == 0)
    {
        uart_puts("OK CAN_RX EMPTY\r\n");
        return;
    }

    check_and_print_can_rx();
}

static void CAN1_Configuration(uint8_t mode)
{
    CAN_InitTypeDef Can1_init_struct;
    CAN_FilterInitTypeDef Can1_FilterInit = {0};

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_CAN1, ENABLE);

    CAN_StructInit(&Can1_init_struct);
    Can1_init_struct.CAN_Mode = mode;
    Can1_init_struct.CAN_ABOM = ENABLE; // Automatic Bus-Off Management
    Can1_init_struct.CAN_NART = ENABLE; // Matches CanCase hcan.Init.AutoRetransmission = DISABLE

    /* Reference Working CanCase Project Timing:
     * System Clock = 72 MHz (HSE 8MHz * 9 PLL)
     * APB1 Clock = 36 MHz (HCLK / 2)
     * Prescaler register = 8 (Hardware divisor = 8 + 1 = 9)
     * Time Quantum: tq = 9 / 36 MHz = 250.0 ns
     * SyncSeg = 1 tq
     * BS1 (TSEG1) = 4 tq (CAN_BS1_4tq = 0x03)
     * BS2 (TSEG2) = 3 tq (CAN_BS2_3tq = 0x02)
     * Total BLT Cycles = 1 + 4 + 3 = 8 tq
     * Sampling Point = (1 + 4) / 8 = 5 / 8 = 62.5% (~62%)
     * SJW = 1 tq (CAN_SJW_1tq = 0x00)
     * Baud Rate = 36,000,000 / (9 * 8) = 500,000 Bit/s (Exact 500 kBaud, 0.00% error)
     * Hardware BTR Register = 0x00230008
     */
    Can1_init_struct.CAN_Prescaler = 8;
    Can1_init_struct.CAN_BS1 = CAN_BS1_4tq;
    Can1_init_struct.CAN_BS2 = CAN_BS2_3tq;
    Can1_init_struct.CAN_SJW = CAN_SJW_1tq;

    CAN_Init(CAN1, &Can1_init_struct);

    /* Filter 0: 32-bit ID & Mask set to 0 (Accept-All / Promiscuous) */
    Can1_FilterInit.CAN_FilterNumber = 0;
    Can1_FilterInit.CAN_FilterMode = CAN_FilterMode_IdMask;
    Can1_FilterInit.CAN_FilterScale = CAN_FilterScale_32bit;
    Can1_FilterInit.CAN_FilterIdHigh = 0x0000;
    Can1_FilterInit.CAN_FilterIdLow = 0x0000;
    Can1_FilterInit.CAN_FilterMaskIdHigh = 0x0000;
    Can1_FilterInit.CAN_FilterMaskIdLow = 0x0000;
    Can1_FilterInit.CAN_FilterFIFOAssignment = CAN_Filter_FIFO0;
    Can1_FilterInit.CAN_FilterActivation = ENABLE;
    CAN_FilterInit(&Can1_FilterInit);

    CAN_OperatingModeRequest(CAN1, CAN_OperatingMode_Normal);
    current_can_mode = mode;
}

static void handle_can_mode_command(const char *args)
{
    char mode_tok[16];
    next_token(args, mode_tok, sizeof(mode_tok));

    if (str_eq_ci(mode_tok, "LOOP") || str_eq_ci(mode_tok, "LOOPBACK"))
    {
        CAN1_Configuration(CAN_Mode_LoopBack);
        uart_puts("OK CAN_MODE=LOOPBACK (Self-test active, internal loop)\r\n");
    }
    else if (str_eq_ci(mode_tok, "NORMAL"))
    {
        CAN1_Configuration(CAN_Mode_Normal);
        uart_puts("OK CAN_MODE=NORMAL (Physical bus active on PA11/PA12)\r\n");
    }
    else
    {
        uart_puts("ERR USAGE: CANMODE <NORMAL|LOOPBACK>\r\n");
    }
}

static void handle_can_test_command(void)
{
    CanTxMsg test_msg = {0};
    uint8_t mbox;

    /* Flush any pending mailboxes so CANTEST always has a free mailbox */
    CAN_CancelTransmit(CAN1, 0);
    CAN_CancelTransmit(CAN1, 1);
    CAN_CancelTransmit(CAN1, 2);

    test_msg.StdId = 0x123;
    test_msg.IDE = CAN_Id_Standard;
    test_msg.RTR = CAN_RTR_Data;
    test_msg.DLC = 4;
    test_msg.Data[0] = 0xDE;
    test_msg.Data[1] = 0xAD;
    test_msg.Data[2] = 0xBE;
    test_msg.Data[3] = 0xEF;

    mbox = CAN_Transmit(CAN1, &test_msg);

    delay_ms(10);

    uint32_t tsr = CAN1->TSR;
    uint8_t txok = (tsr & (CAN_TSR_TXOK0 | CAN_TSR_TXOK1 | CAN_TSR_TXOK2)) ? 1 : 0;
    uint8_t terr = (tsr & (CAN_TSR_TERR0 | CAN_TSR_TERR1 | CAN_TSR_TERR2)) ? 1 : 0;

    uart_puts("OK CAN_TEST TX ID=0x123 MBOX=");
    uart_put_uint(mbox);
    uart_puts(" TXOK=");
    uart_put_uint(txok);
    uart_puts(" TERR=");
    uart_put_uint(terr);
    uart_puts(" MODE=");
    uart_puts((current_can_mode == CAN_Mode_LoopBack) ? "LOOPBACK" : "NORMAL");
    uart_puts(" TEC=");
    uart_put_uint(CAN_GetLSBTransmitErrorCounter(CAN1));
    uart_puts(" REC=");
    uart_put_uint(CAN_GetReceiveErrorCounter(CAN1));
    uart_puts(" ERR=0x");
    uart_put_hex(CAN_GetLastErrorCode(CAN1), 2);
    uart_puts("\r\n");

    check_and_print_can_rx();
}

static void handle_hw_test_command(void)
{
    GPIO_InitTypeDef gpio_init;
    uint8_t read_high, read_low;
    uint8_t swapped_high, swapped_low;

    uart_puts("--- MCP2551 HARDWARE TRANSCEIVER TEST ---\r\n");

    /* Test A: PA12 is Output TX, PA11 is Input RX */
    gpio_init.GPIO_Pin = GPIO_Pin_12;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio_init);

    gpio_init.GPIO_Pin = GPIO_Pin_11;
    gpio_init.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpio_init);

    /* Drive PA12 HIGH (Recessive) -> MCP2551 Pin 4 (RXD) should be HIGH (1) */
    GPIO_SetBits(GPIOA, GPIO_Pin_12);
    delay_ms(5);
    read_high = GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_11);

    /* Drive PA12 LOW (Dominant) -> MCP2551 Pin 4 (RXD) should be LOW (0) */
    GPIO_ResetBits(GPIOA, GPIO_Pin_12);
    delay_ms(5);
    read_low = GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_11);

    /* Release PA12 back to HIGH */
    GPIO_SetBits(GPIOA, GPIO_Pin_12);

    uart_puts("Test A (PA12->TXD, PA11<-RXD): TX_HIGH->RX=");
    uart_put_uint(read_high);
    uart_puts(" | TX_LOW->RX=");
    uart_put_uint(read_low);
    uart_puts("\r\n");

    /* Test B: Check if PA11 and PA12 are physically swapped on breadboard */
    gpio_init.GPIO_Pin = GPIO_Pin_11;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio_init);

    gpio_init.GPIO_Pin = GPIO_Pin_12;
    gpio_init.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpio_init);

    /* Drive PA11 HIGH */
    GPIO_SetBits(GPIOA, GPIO_Pin_11);
    delay_ms(5);
    swapped_high = GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_12);

    /* Drive PA11 LOW */
    GPIO_ResetBits(GPIOA, GPIO_Pin_11);
    delay_ms(5);
    swapped_low = GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_12);

    /* Release PA11 back to HIGH */
    GPIO_SetBits(GPIOA, GPIO_Pin_11);

    uart_puts("Test B (PA11->TXD, PA12<-RXD): TX_HIGH->RX=");
    uart_put_uint(swapped_high);
    uart_puts(" | TX_LOW->RX=");
    uart_put_uint(swapped_low);
    uart_puts("\r\n");

    /* Restore CAN GPIO and CAN peripheral */
    CAN_GPIO_Config();
    CAN1_Configuration(current_can_mode);

    if (read_high == 1 && read_low == 0)
    {
        uart_puts("DIAGNOSIS: >> MCP2551 LOOPBACK WORKING! Transceiver & wiring PA11/PA12 are CORRECT! <<\r\n");
    }
    else if (swapped_high == 1 && swapped_low == 0)
    {
        uart_puts("DIAGNOSIS: >> PINS ARE SWAPPED! Swap PA11 and PA12 jumper wires on your breadboard! <<\r\n");
    }
    else
    {
        uart_puts("DIAGNOSIS: >> TRANSCEIVER NOT RESPONDING! Check MCP2551 5V power and Pin 8 (Rs) to GND! <<\r\n");
    }
}

static void process_uart_command(void)
{
    char line[UART_RX_BUF_SIZE];
    char cmd[16];
    const char *rest;

    if (uart_rx_overflow)
    {
        uart_rx_overflow = 0;
        uart_puts("ERR RX_OVERFLOW\r\n");
    }

    if (!uart_cmd_ready)
    {
        return;
    }

    for (uint8_t i = 0; i < UART_RX_BUF_SIZE; i++)
    {
        line[i] = uart_rx_buf[i];
        if (line[i] == '\0')
        {
            break;
        }
    }
    line[UART_RX_BUF_SIZE - 1] = '\0';

    uart_rx_len = 0;
    uart_cmd_ready = 0;

    rest = next_token(line, cmd, sizeof(cmd));
    if (cmd[0] == '\0')
    {
        return;
    }

    if (str_eq_ci(cmd, "T"))
    {
        uart_puts("Hello\r\n");
    }
    else if (str_eq_ci(cmd, "PING"))
    {
        uart_puts("OK PONG\r\n");
    }
    else if (str_eq_ci(cmd, "HELP"))
    {
        uart_puts("OK CMDS: PING STATUS LED CAN CANRX CANMODE CANTEST HWTEST HB\r\n");
    }
    else if (str_eq_ci(cmd, "STATUS"))
    {
        send_status_line("OK");
    }
    else if (str_eq_ci(cmd, "LED"))
    {
        handle_led_command(rest);
    }
    else if (str_eq_ci(cmd, "HB"))
    {
        char mode[8];
        next_token(rest, mode, sizeof(mode));
        if (str_eq_ci(mode, "ON") || str_eq_ci(mode, "1"))
        {
            heartbeat_enabled = 1;
            uart_puts("OK HB=1\r\n");
        }
        else if (str_eq_ci(mode, "OFF") || str_eq_ci(mode, "0"))
        {
            heartbeat_enabled = 0;
            CAN1_Configuration(current_can_mode);
            uart_puts("OK HB=0 (CAN error counters reset)\r\n");
        }
        else
        {
            uart_puts("ERR INVALID_HB_MODE\r\n");
        }
    }
    else if (str_eq_ci(cmd, "CANRESET"))
    {
        CAN1_Configuration(current_can_mode);
        uart_puts("OK CAN_RESET\r\n");
    }
    else if (str_eq_ci(cmd, "CAN"))
    {
        handle_can_tx_command(rest);
    }
    else if (str_eq_ci(cmd, "CANRX"))
    {
        handle_can_rx_command();
    }
    else if (str_eq_ci(cmd, "CANMODE"))
    {
        handle_can_mode_command(rest);
    }
    else if (str_eq_ci(cmd, "CANTEST"))
    {
        handle_can_test_command();
    }
    else if (str_eq_ci(cmd, "HWTEST"))
    {
        handle_hw_test_command();
    }
    else
    {
        uart_puts("ERR UNKNOWN_CMD\r\n");
    }
}

/**********************************************************
 * USART1 interrupt request handler: buffer line-terminated
 * commands for main-loop dispatch
 *********************************************************/
void USART1_IRQHandler(void)
{
    /* RXNE handler */
    if(USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        uint8_t ch = (uint8_t)USART_ReceiveData(USART1);

        if (uart_cmd_ready)
        {
            return;
        }

        if (ch == '\r' || ch == '\n')
        {
            if (uart_rx_len > 0)
            {
                uart_rx_buf[uart_rx_len] = '\0';
                uart_cmd_ready = 1;
            }
        }
        else if (uart_rx_len < (UART_RX_BUF_SIZE - 1))
        {
            uart_rx_buf[uart_rx_len++] = (char)ch;
        }
        else
        {
            uart_rx_len = 0;
            uart_rx_overflow = 1;
        }
    }

    /* ------------------------------------------------------------ */
    /* Other USART1 interrupts handler can go here ...             */
}

void CAN_GPIO_Config(void) 
{
    GPIO_InitTypeDef gpio_init;

    /* Enable GPIOA and AFIO clock */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);

    /* Disable JTAG-DP to prevent pin conflicts (matches __HAL_AFIO_REMAP_SWJ_NOJTAG in reference project) */
    GPIO_PinRemapConfig(GPIO_Remap_SWJ_NoJTRST, ENABLE);

    /* Reference CanCase Working Pin Mapping:
     * PA11 = CAN1_RX (Input Floating, matches HAL_GPIO_Init GPIO_MODE_INPUT / GPIO_NOPULL)
     * PA12 = CAN1_TX (Alternate Function Push-Pull @ 50MHz)
     */
    gpio_init.GPIO_Pin = GPIO_Pin_11;
    gpio_init.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpio_init);

    gpio_init.GPIO_Pin = GPIO_Pin_12;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpio_init);
}


int main(void)
{
    // initialize the system frequency @ 72Mhz
    SystemInit();
    // Delay initialize
    delay_init();
    // all LED initialize
    FM_Led_Init();
    // Push button initialize (GPIOB Pin 15)
    button_setup();
	/* Initialize USART1 */
    USART1_Init();

    CAN_GPIO_Config();

    CanTxMsg can1_txMasage1 = {0}, can1_txMasage2 = {0};

    can1_txMasage1.StdId = 0x50;
    can1_txMasage1.IDE = CAN_Id_Standard;
    can1_txMasage1.RTR = CAN_RTR_Data;
    can1_txMasage1.DLC = 8;
    can1_txMasage1.Data[0] = MyStr[0];
    can1_txMasage1.Data[4] = MyStr[4];

    can1_txMasage2.StdId = 0x51;
    can1_txMasage2.IDE = CAN_Id_Standard;
    can1_txMasage2.RTR = CAN_RTR_Data;
    can1_txMasage2.DLC = 8;
    can1_txMasage2.Data[1] = MyStr[1];
    can1_txMasage2.Data[5] = MyStr[5];

    // Initialize CAN in Normal Mode with Filter 0 (Accept-All)
    CAN1_Configuration(CAN_Mode_Normal);

    uart_puts("STM32 READY (72MHz SYSCLK / 36MHz APB1 / CAN 500k)\r\n");

    while (1)
    {
        // 500 ticks * 10 ms = 5000 ms (5 seconds)
        for (uint16_t tick = 0; tick < 50; tick++)
        {
            delay_ms(10);
            process_uart_command();
            check_and_print_can_rx();
        }

        if (heartbeat_enabled)
        {
            FM_Led_Toggle(LED_1);

            uint8_t mbox1 = CAN_Transmit(CAN1, &can1_txMasage1);
            uint8_t mbox2 = CAN_Transmit(CAN1, &can1_txMasage2);

            // uart_puts("TX ID=0x050 MBOX=");
            // uart_put_uint(mbox1);
            // uart_puts(" | TX ID=0x051 MBOX=");
            // uart_put_uint(mbox2);
            // uart_puts("\r\n");

            /* If mailboxes are full (no ACK on bus), flush so we can retry fresh */
            if (mbox1 == CAN_TxStatus_NoMailBox || mbox2 == CAN_TxStatus_NoMailBox)
            {
                CAN_CancelTransmit(CAN1, 0);
                CAN_CancelTransmit(CAN1, 1);
                CAN_CancelTransmit(CAN1, 2);
            }

            send_status_line("TELEM");
        }
    }
}