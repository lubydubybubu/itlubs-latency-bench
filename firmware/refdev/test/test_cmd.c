/* Console command parser (src/cmd.c). */
#include <string.h>

#include "check.h"
#include "cmd.h"
#include "refdev.h"
#include "uartcfg.h"

static struct ref_cmd c;

static uint8_t kind(const char *line)
{
    ref_cmd_parse(line, &c);
    return c.kind;
}

static void t_uart(void)
{
    CASE("USART1 BRR (16 x USARTDIV = PCLK2 / baud, rounded)");
    CHECK_EQ(ref_uart_baud_for(144000000u), 921600);
    CHECK_EQ(ref_uart_brr(144000000u, 921600u), 156); /* 0x009C, not (156 << 4 | 4) = 2500 (57600 baud) */
    CHECK_EQ(ref_uart_actual(144000000u, 156), 923077);
    CHECK(ref_uart_err_ppm(144000000u, 921600u) < 2000);
    CHECK_EQ(144000000u / 2500u, 57600); /* what the old value gave */
    /* HSE failed: HSI 8 MHz cannot make 921600 within 2 %, so 115200 */
    CHECK(ref_uart_err_ppm(8000000u, 921600u) > REF_UART_MAX_ERR_PPM);
    CHECK_EQ(ref_uart_baud_for(8000000u), 115200);
    CHECK_EQ(ref_uart_brr(8000000u, 115200u), 69);
    CHECK(ref_uart_err_ppm(8000000u, 115200u) < 10000);
}

int main(void)
{
    t_uart();
    CASE("basic");
    CHECK_EQ(kind(""), REF_CMD_NONE);
    CHECK_EQ(kind("  \r\n"), REF_CMD_NONE);
    CHECK_EQ(kind("help"), REF_CMD_HELP);
    CHECK_EQ(kind("STATUS"), REF_CMD_STATUS);
    CHECK_EQ(kind("STATUS x"), REF_CMD_ERR);
    CHECK(!strcmp(c.reason, "args"));
    CHECK(!strcmp(c.word, "STATUS"));
    CHECK_EQ(kind("FOO 1"), REF_CMD_ERR);
    CHECK(!strcmp(c.reason, "unknown"));
    CHECK(!strcmp(c.word, "FOO"));

    CASE("MODE");
    CHECK_EQ(kind("MODE"), REF_CMD_MODE_GET);
    CHECK_EQ(kind("mode fs1k"), REF_CMD_MODE_SET);
    CHECK_EQ(c.mode, REF_MODE_FS1K);
    CHECK_EQ(kind("MODE HS8K\r"), REF_CMD_MODE_SET);
    CHECK_EQ(c.mode, REF_MODE_HS8K);
    CHECK_EQ(kind("MODE hs2x"), REF_CMD_MODE_SET);
    CHECK_EQ(c.mode, REF_MODE_HS2X);
    CHECK_EQ(kind("MODE 3"), REF_CMD_MODE_SET);
    CHECK_EQ(c.mode, REF_MODE_HS3X);
    CHECK_EQ(kind("MODE 4"), REF_CMD_ERR);
    CHECK_EQ(kind("MODE hs16k"), REF_CMD_ERR);
    CHECK_EQ(ref_mode_parse("Hs3X"), 3);
    CHECK(!strcmp(ref_mode_name(1), "hs8k"));

    CASE("DELAY");
    CHECK_EQ(kind("DELAY"), REF_CMD_DELAY_GET);
    CHECK_EQ(kind("DELAY 0"), REF_CMD_DELAY_SET);
    CHECK_EQ(c.a, 0);
    CHECK_EQ(kind("DELAY 100000"), REF_CMD_DELAY_SET);
    CHECK_EQ(kind("DELAY 100001"), REF_CMD_ERR);
    CHECK_EQ(kind("DELAY -1"), REF_CMD_ERR);
    CHECK_EQ(kind("DELAY 99999999999"), REF_CMD_ERR);
    CHECK_EQ(kind("DELAY 12x"), REF_CMD_ERR);

    CASE("CHEAT");
    CHECK_EQ(kind("CHEAT"), REF_CMD_CHEAT_GET);
    CHECK_EQ(kind("CHEAT OFF"), REF_CMD_CHEAT_SET);
    CHECK_EQ(c.a, 0);
    CHECK_EQ(kind("CHEAT 3000"), REF_CMD_CHEAT_SET);
    CHECK_EQ(c.a, 3000);
    CHECK_EQ(c.b, 0);
    CHECK_EQ(kind("CHEAT 3000 800 6"), REF_CMD_CHEAT_SET);
    CHECK_EQ(c.b, 800);
    CHECK_EQ(c.c, 6);
    CHECK_EQ(kind("CHEAT 0"), REF_CMD_ERR);
    CHECK_EQ(kind("CHEAT 3000 800 1"), REF_CMD_ERR);
    CHECK_EQ(kind("CHEAT 3000 800 9"), REF_CMD_ERR);
    CHECK_EQ(kind("CHEAT 3000 0"), REF_CMD_ERR);
    CHECK_EQ(kind("CHEAT 3000 800 6 1"), REF_CMD_ERR);

    CASE("TX MOTION LOG ENUM");
    CHECK_EQ(kind("TX stream"), REF_CMD_TX);
    CHECK_EQ(c.a, 1);
    CHECK_EQ(kind("TX EVENT"), REF_CMD_TX);
    CHECK_EQ(c.a, 0);
    CHECK_EQ(kind("TX"), REF_CMD_ERR);
    CHECK_EQ(kind("MOTION 127"), REF_CMD_MOTION);
    CHECK_EQ(kind("MOTION 128"), REF_CMD_ERR);
    CHECK_EQ(kind("LOG off"), REF_CMD_LOG);
    CHECK_EQ(c.a, 0);
    CHECK_EQ(kind("ENUMLOG"), REF_CMD_ENUMLOG);
    CHECK_EQ(kind("enumlog clear"), REF_CMD_ENUMLOG_CLEAR);
    CHECK_EQ(kind("ENUMCHECK"), REF_CMD_ENUMCHECK);

    CASE("hostile input");
    char longw[300];
    memset(longw, 'A', sizeof longw - 1);
    longw[sizeof longw - 1] = 0;
    CHECK_EQ(kind(longw), REF_CMD_ERR);
    CHECK_EQ(kind("MODE aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), REF_CMD_ERR);
    CHECK_EQ(kind("a b c d e f g h"), REF_CMD_ERR);
    CHECK_EQ(kind("DELAY 1 2"), REF_CMD_ERR);

    printf("test_cmd: ok (console commands, USART1 BRR at 144 MHz and the 8 MHz fallback)\n");
    return 0;
}
