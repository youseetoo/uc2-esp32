// Host test: which firmware image may go onto which CAN node.
#include "../../main/src/canopen/OtaImage.h"
#include "test_harness.h"

using OtaImage::fits;

static void test_role()
{
    OtaImage::Role r("esp32_UC2_canopen_slave_motor_release_motY.bin");
    CHECK(r.len == strlen("UC2_canopen_slave_motor") && !strncmp(r.name, "UC2_canopen_slave_motor", r.len));
    CHECK(r.axis == 'Y');
    OtaImage::Role led("esp32_UC2_canopen_slave_led_release.bin");
    CHECK(led.len == strlen("UC2_canopen_slave_led") && led.axis == 0);
}

static void test_fits()
{
    const char *led = "esp32_UC2_canopen_slave_led_release.bin";
    const char *motY = "esp32_UC2_canopen_slave_motor_release_motY.bin";
    const char *motA = "esp32_UC2_canopen_slave_motor_release_motA.bin";
    const char *motor = "esp32_UC2_canopen_slave_motor_release.bin";
    CHECK(fits(led, led, 30));
    CHECK(fits("esp32_UC2_canopen_slave_led_debug.bin", led, 30));
    CHECK(!fits(motY, led, 30));
    CHECK(!fits(led, motY, 12));
    CHECK(!fits("esp32_UC2_canopen_slave_accelmotor_release.bin", motor, 11));
    CHECK(!fits("esp32_UC2_canopen_slave_gpio_led_release.bin", "esp32_UC2_canopen_slave_gpio_release.bin", 60));
    CHECK(!fits("esp32_UC2_canopen_master_release.bin", motY, 12));
    // the axis
    CHECK(fits(motY, motY, 12));
    CHECK(!fits(motA, motY, 12));
    CHECK(!fits(motor, motY, 12)); // would come up as node 11
    CHECK(fits(motA, motor, 10));  // a renumbered board gets the image of its axis
    CHECK(fits(motor, motor, 10)); // same image as it has: its id is stored
    CHECK(fits(motY, motY, 14));
}

static void test_name_in_image()
{
    static uint8_t image[4096];
    memset(image, 0xAB, sizeof(image));
    CHECK(OtaImage::nameIn(image, sizeof(image)) == nullptr);
    strcpy((char *)image + OtaImage::TAG_OFFSET, "esp32_UC2_canopen_slave_led_release.bin");
    CHECK(OtaImage::nameIn(image, sizeof(image)) != nullptr);
    CHECK(OtaImage::nameIn(image, 0x130) == nullptr);
    memset(image + OtaImage::TAG_OFFSET + 6, 'x', sizeof(OtaImage::Tag)); // no end
    CHECK(OtaImage::nameIn(image, sizeof(image)) == nullptr);
}

int main()
{
    test_role();
    test_fits();
    test_name_in_image();
    FINISH("ota_image");
}
