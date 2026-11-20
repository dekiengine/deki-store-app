#pragma once

// The device the store runs on, as the store's device list
// (hugo-dekiengine/data/store_devices.yaml) describes it: which builds it
// takes, its family, what it has and its screen. FileForDevice compares each
// app's files with this.

#include <cstdint>
#include <string>
#include <vector>

namespace Store
{

struct DeviceProfile
{
    std::string id;      // the model, as the device list names it
    std::string name;    // as people read it
    std::string target;  // the builds it takes
    std::string family;  // the boards that are one machine for an app
    std::vector<std::string> has;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
};

/// The model with this id from the devices the store app knows, or nullptr.
const DeviceProfile* FindDevice(const std::string& id);

/// Every model the store app knows, for the computer build's settings.
const std::vector<DeviceProfile>& KnownDevices();

}  // namespace Store
