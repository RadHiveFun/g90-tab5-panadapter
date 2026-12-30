"""Exercise actual UAC2 clock discovery and USB request code under ASan/UBSan."""
import os
from pathlib import Path
import subprocess
import tempfile


def function(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


STUBS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define UAC_CS_INTERFACE 0x24
#define UAC_AC_INPUT_TERMINAL 2
#define UAC_AC_OUTPUT_TERMINAL 3
#define UAC2_AC_CLOCK_SOURCE 0x0a
#define UAC2_CONTROL_ACCESS_MASK 3
#define UAC2_CLOCK_FREQUENCY_CONTROL 1
#define UAC2_CS_CUR 1
#define USB_BM_REQUEST_TYPE_DIR_OUT 0
#define USB_BM_REQUEST_TYPE_TYPE_CLASS 0x20
#define USB_BM_REQUEST_TYPE_RECIP_INTERFACE 1
#define ESP_OK 0
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_LOGI(...) ((void)0)
#define UAC_RETURN_ON_FALSE(exp, err, msg) do { if (!(exp)) return err; } while (0)
typedef int esp_err_t;
typedef struct { uint8_t ctrl_iface_num; } uac_host_device_t;
typedef struct { uint8_t clock_source; } uac_iface_alt_t;
typedef struct { uac_host_device_t *parent; uac_iface_alt_t iface_alt[2];
                 unsigned cur_alt; } uac_iface_t;
typedef struct { uint8_t bmRequestType, bRequest; uint16_t wValue, wIndex, wLength;
                 uint8_t *data; } uac_cs_request_t;
static uac_cs_request_t captured;
static uint8_t payload[4];
static unsigned sent;
static esp_err_t request_result;
static esp_err_t uac_cs_request_set(uac_host_device_t *dev, const uac_cs_request_t *req) {
    assert(dev); assert(req->wLength == 4);
    captured = *req; memcpy(payload, req->data, 4); ++sent;
    return request_result;
}
'''

CASES = r'''
int main(void) {
    // Clock IDs intentionally differ from the bridge's ID 4. Follow terminal
    // links in either direction, including a clock declared before its terminal.
    uint8_t descriptors[] = {
        9,0x24,1,0,2,0,54,0,0,
        8,0x24,0x0a,17,3,3,0,0,
        17,0x24,2,6,1,1,0,17,2,3,0,0,0,0,0,0,0,
        12,0x24,3,8,1,3,0,6,29,0,0,0,
        8,0x24,0x0a,29,3,3,0,0
    };
    assert(sizeof(descriptors) == 54);
    assert(_uac2_find_writable_clock(descriptors, 6) == 17);
    assert(_uac2_find_writable_clock(descriptors, 8) == 29);
    assert(_uac2_find_writable_clock(descriptors, 19) == 0);
    descriptors[14] = 1; // read-only frequency control
    assert(_uac2_find_writable_clock(descriptors, 6) == 0);
    descriptors[14] = 3;
    descriptors[16 + 8] = 99; // terminal points to an absent clock
    assert(_uac2_find_writable_clock(descriptors, 6) == 0);
    descriptors[24] = 17;
    descriptors[11] = 4; // same ID on another entity subtype isn't a clock
    assert(_uac2_find_writable_clock(descriptors, 6) == 0);
    descriptors[11] = 0x0a;
    descriptors[46] = 0; // malformed length must terminate parsing
    assert(_uac2_find_writable_clock(descriptors, 8) == 0);
    descriptors[46] = 8;
    descriptors[46] = 9; // descriptor overruns AC total
    assert(_uac2_find_writable_clock(descriptors, 8) == 0);
    descriptors[46] = 8;
    descriptors[0] = 8;
    assert(_uac2_find_writable_clock(descriptors, 6) == 0);
    assert(_uac2_find_writable_clock(NULL, 6) == 0);

    uac_host_device_t device = {.ctrl_iface_num = 3};
    uac_iface_t iface = {.parent = &device, .cur_alt = 1};
    iface.iface_alt[1].clock_source = 29;
    assert(uac_cs_request_set_clock_frequency(&iface, 48000) == ESP_OK);
    assert(sent == 1 && captured.bmRequestType == 0x21 && captured.bRequest == 1);
    assert(captured.wValue == 0x0100 && captured.wIndex == 0x1d03 && captured.wLength == 4);
    const uint8_t expected[] = {0x80,0xbb,0,0};
    assert(memcmp(payload, expected, 4) == 0);
    request_result = 0x107;
    assert(uac_cs_request_set_clock_frequency(&iface, 96000) == 0x107);
    const uint8_t expected96[] = {0,0x77,1,0};
    assert(sent == 2 && memcmp(payload, expected96, 4) == 0);
    iface.iface_alt[1].clock_source = 0;
    assert(uac_cs_request_set_clock_frequency(&iface, 48000) == ESP_ERR_NOT_SUPPORTED);
    assert(sent == 2);
    puts("UAC2 clock: terminal links, access, malformed descriptors and 4-byte requests passed");
}
'''


def main():
    source = (Path(__file__).resolve().parents[1] /
              'components/espressif__usb_host_uac/uac_host.c').read_text()
    actual = function(source, 'static uint8_t _uac2_find_writable_clock(')
    # Skip the forward declaration.
    actual += '\n' + function(source[source.index('/**\n * @brief UAC2 class'):],
                              'static esp_err_t uac_cs_request_set_clock_frequency(')
    with tempfile.TemporaryDirectory(prefix='g90-uac2-clock-', dir=Path(__file__).resolve().parents[1] / 'build-g90') as tmp:
        test, binary = Path(tmp) / 'test.c', Path(tmp) / 'test'
        test.write_text(STUBS + actual + CASES)
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra',
                        '-Werror', '-g', '-fsanitize=address,undefined', str(test),
                        '-o', str(binary)], check=True)
        return subprocess.run([str(binary)]).returncode


if __name__ == '__main__':
    raise SystemExit(main())
