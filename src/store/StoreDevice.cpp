#include "StoreDevice.h"

namespace Store
{

const std::vector<DeviceProfile>& KnownDevices()
{
    // The same as hugo-dekiengine/data/store_devices.yaml: a model the site
    // lists is a model this app can be.
    static const std::vector<DeviceProfile> devices = {
        { "anbernic-rg40xxh",
          "Anbernic RG40XX H",
          "anbernic-rg40xxh",
          "anbernic-rg40xxh",
          { "buttons", "wifi", "bluetooth", "external-storage", "filesystem", "threads" },
          640,
          480 },
        { "lilygo-t-deck",
          "LilyGO T-Deck",
          "tactility-esp32s3",
          "lilygo-t-deck",
          { "keyboard", "trackball", "touch", "wifi", "bluetooth", "lora", "external-storage", "psram", "spi", "i2c",
            "filesystem", "threads" },
          320,
          240 },
        { "lilygo-t-deck-plus",
          "LilyGO T-Deck Plus",
          "tactility-esp32s3",
          "lilygo-t-deck",
          { "keyboard", "trackball", "touch", "wifi", "bluetooth", "lora", "gps", "external-storage", "psram", "spi",
            "i2c", "filesystem", "threads" },
          320,
          240 },
    };
    return devices;
}

const DeviceProfile* FindDevice(const std::string& id)
{
    for (const DeviceProfile& device : KnownDevices())
    {
        if (device.id == id)
        {
            return &device;
        }
    }
    return nullptr;
}

}  // namespace Store
