#include "test.h"
int t_fail, t_run;

void test_fmt(void);
void test_units(void);
void test_trigger(void);
void test_render(void);
void test_keys(void);
void test_measure(void);
void test_cal(void);
void test_control(void);
void test_autoset(void);
void test_flashmap(void);
void test_fake_flash(void);
void test_capname(void);
void test_csv(void);
void test_capsave(void);
void test_msc(void);
void test_usb_std(void);
void test_bytefifo(void);
void test_stream_proto(void);
void test_logger(void);
void test_gen(void);
void test_control_gen(void);
void test_ilv(void);
void test_settings(void);
void test_cfgfile(void);
void test_signals(void);

int main(void) {
    test_fmt();
    test_units();
    test_trigger();
    test_render();
    test_keys();
    test_measure();
    test_cal();
    test_control();
    test_autoset();
    test_flashmap();
    test_fake_flash();
    test_capname();
    test_csv();
    test_capsave();
    test_msc();
    test_usb_std();
    test_bytefifo();
    test_stream_proto();
    test_logger();
    test_gen();
    test_control_gen();
    test_ilv();
    test_settings();
    test_cfgfile();
    test_signals();
    printf("%d checks, %d failed\n", t_run, t_fail);
    return t_fail != 0;
}
