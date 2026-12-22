#pragma once

#include "overlay/hud_renderer.h"

#include <string>
#include <vector>

class ConfigManager {
public:
    explicit ConfigManager(const std::string& configDir = "");

    void setDirectory(const std::string& configDir);
    const std::string& directory() const { return dir_; }

    bool loadLastConfig(OverlayConfig& cfg) const;
    bool saveLastConfig(const OverlayConfig& cfg) const;

    bool saveProfile(const std::string& name, OverlayConfig& cfg) const;
    bool loadProfile(const std::string& name, OverlayConfig& cfg) const;
    bool deleteProfile(const std::string& name) const;
    std::vector<std::string> listProfiles() const;

    static void resetDefaults(OverlayConfig& cfg);
    static std::string sanitizeName(const std::string& name);

private:
    bool saveToFile(const std::string& path, const OverlayConfig& cfg) const;
    bool loadFromFile(const std::string& path, OverlayConfig& cfg) const;

    std::string dir_;
};
