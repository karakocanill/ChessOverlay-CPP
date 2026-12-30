#include "config/config_manager.h"
#include "analysis/trap_elo.h"
#include "input/hold_trigger.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

ConfigManager::ConfigManager(const std::string& configDir) {
    if (!configDir.empty()) {
        setDirectory(configDir);
    }
}

void ConfigManager::setDirectory(const std::string& configDir) {
    dir_ = configDir;
    std::error_code ec;
    if (!dir_.empty()) {
        fs::create_directories(dir_, ec);
    }
}

std::string ConfigManager::sanitizeName(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += '_';
        }
    }
    if (out.empty()) out = "profil";
    if (out == "last_config") out = "profil_1";
    return out;
}

void ConfigManager::resetDefaults(OverlayConfig& cfg) {
    OverlayConfig def;
    bool keepPanel = cfg.showPanel;
    cfg = def;
    cfg.showPanel = keepPanel;
}

bool ConfigManager::saveToFile(const std::string& path, const OverlayConfig& cfg) const {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) return false;

    out << "targetElo=" << cfg.targetElo << "\n";
    out << "arrowCount=" << cfg.arrowCount << "\n";
    out << "arrowOpacity=" << cfg.arrowOpacity << "\n";
    out << "antiObs=" << (cfg.antiObs ? 1 : 0) << "\n";
    out << "showArrows=" << (cfg.showArrows ? 1 : 0) << "\n";
    out << "showEvalBar=" << (cfg.showEvalBar ? 1 : 0) << "\n";
    out << "showThreat=" << (cfg.showThreat ? 1 : 0) << "\n";
    out << "showMoveBadge=" << (cfg.showMoveBadge ? 1 : 0) << "\n";
    out << "showMistakeReason=" << (cfg.showMistakeReason ? 1 : 0) << "\n";
    out << "showBoardBounds=" << (cfg.showBoardBounds ? 1 : 0) << "\n";
    out << "snapManualSelection=" << (cfg.snapManualSelection ? 1 : 0) << "\n";
    out << "myColor=" << cfg.myColor << "\n";
    out << "autoDetectBoard=" << (cfg.autoDetectBoard ? 1 : 0) << "\n";
    out << "autoFlip=" << (cfg.autoFlip ? 1 : 0) << "\n";
    out << "flipped=" << (cfg.flipped ? 1 : 0) << "\n";
    out << "coachMode=" << (cfg.coachMode ? 1 : 0) << "\n";
    out << "hintLadder=" << (cfg.hintLadder ? 1 : 0) << "\n";
    out << "coachShowBoardBox=" << (cfg.coachShowBoardBox ? 1 : 0) << "\n";
    out << "coachTrapTests=" << (cfg.coachTrapTests ? 1 : 0) << "\n";
    out << "coachTargetElo=" << cfg.coachTargetElo << "\n";
    out << "coachPlayerAccuracy=" << cfg.coachPlayerAccuracy << "\n";
    out << "coachArrowCount=" << cfg.coachArrowCount << "\n";
    out << "coachUsername=" << cfg.coachUsername << "\n";
    out << "trapWheel=" << (cfg.trapWheel ? 1 : 0) << "\n";
    out << "trapWheelWhite=" << cfg.trapWheelWhite << "\n";
    out << "trapWheelBlack=" << cfg.trapWheelBlack << "\n";
    out << "trapElo=" << cfg.trapElo << "\n";
    out << "trapAutoWhite=" << cfg.trapAutoWhite << "\n";
    out << "trapAutoBlack=" << cfg.trapAutoBlack << "\n";
    out << "trapHoldMs=" << cfg.trapHoldMs << "\n";
    out << "trapWheelSize=" << cfg.trapWheelSize << "\n";
    out << "trapWheelDim=" << cfg.trapWheelDim << "\n";
    out << "trapWheelTags=" << (cfg.trapWheelTags ? 1 : 0) << "\n";
    out << "trapTriggerVk=" << cfg.trapTriggerVk << "\n";
    out << "activeProfile=" << cfg.activeProfile << "\n";
    return out.good();
}

bool ConfigManager::loadFromFile(const std::string& path, OverlayConfig& cfg) const {
    std::ifstream in(path);
    if (!in.is_open()) return false;

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        try {
            if (key == "targetElo") cfg.targetElo = std::clamp(std::stoi(val), 0, 3000);
            else if (key == "arrowCount") cfg.arrowCount = std::clamp(std::stoi(val), 1, 10);
            else if (key == "arrowOpacity") cfg.arrowOpacity = std::clamp(std::stof(val), 0.25f, 1.0f);
            else if (key == "antiObs") cfg.antiObs = (std::stoi(val) != 0);
            else if (key == "showArrows") cfg.showArrows = (std::stoi(val) != 0);
            else if (key == "showEvalBar") cfg.showEvalBar = (std::stoi(val) != 0);
            else if (key == "showThreat") cfg.showThreat = (std::stoi(val) != 0);
            else if (key == "showMoveBadge") cfg.showMoveBadge = (std::stoi(val) != 0);
            else if (key == "showMistakeReason") cfg.showMistakeReason = (std::stoi(val) != 0);
            else if (key == "showBoardBounds") cfg.showBoardBounds = (std::stoi(val) != 0);
            else if (key == "snapManualSelection") cfg.snapManualSelection = (std::stoi(val) != 0);
            else if (key == "myColor") cfg.myColor = std::clamp(std::stoi(val), 0, 3);
            else if (key == "autoDetectBoard") cfg.autoDetectBoard = (std::stoi(val) != 0);
            else if (key == "coachMode") cfg.coachMode = (std::stoi(val) != 0);
            else if (key == "hintLadder") cfg.hintLadder = (std::stoi(val) != 0);
            else if (key == "coachShowBoardBox") cfg.coachShowBoardBox = (std::stoi(val) != 0);
            else if (key == "coachTrapTests") cfg.coachTrapTests = (std::stoi(val) != 0);
            else if (key == "coachTargetElo") cfg.coachTargetElo = std::clamp(std::stoi(val), 300, 2600);
            else if (key == "coachPlayerAccuracy") cfg.coachPlayerAccuracy = std::clamp(std::stod(val), 35.0, 98.0);
            else if (key == "coachArrowCount") cfg.coachArrowCount = std::clamp(std::stoi(val), 1, 3);
            else if (key == "coachUsername") cfg.coachUsername = val;
            else if (key == "trapWheel") cfg.trapWheel = (std::stoi(val) != 0);
            else if (key == "trapWheelWhite") cfg.trapWheelWhite = trap::wheelIds(trap::wheelTraps(val, 'w'));
            else if (key == "trapWheelBlack") cfg.trapWheelBlack = trap::wheelIds(trap::wheelTraps(val, 'b'));
            else if (key == "trapElo") cfg.trapElo = std::clamp(std::stoi(val), trap::kMinElo, trap::kMaxElo);
            else if (key == "trapAutoWhite") cfg.trapAutoWhite = trap::cleanAutoCount(std::stoi(val));
            else if (key == "trapAutoBlack") cfg.trapAutoBlack = trap::cleanAutoCount(std::stoi(val));
            else if (key == "trapHoldMs") cfg.trapHoldMs = std::clamp(std::stoi(val), 100, 600);
            else if (key == "trapWheelSize") cfg.trapWheelSize = std::clamp(std::stof(val), 0.7f, 1.4f);
            else if (key == "trapWheelDim") cfg.trapWheelDim = std::clamp(std::stof(val), 0.0f, 0.8f);
            else if (key == "trapWheelTags") cfg.trapWheelTags = (std::stoi(val) != 0);
            else if (key == "trapTriggerVk") cfg.trapTriggerVk = input::sanitizeTriggerVk(std::stoi(val));
            else if (key == "activeProfile" && !val.empty()) cfg.activeProfile = val;
        } catch (...) {
            // Ignore malformed individual line
        }
    }
    cfg.autoFlip = true;
    cfg.flipped = false;
    return true;
}

bool ConfigManager::loadLastConfig(OverlayConfig& cfg) const {
    if (dir_.empty()) return false;
    return loadFromFile((fs::path(dir_) / "last_config.ini").string(), cfg);
}

bool ConfigManager::saveLastConfig(const OverlayConfig& cfg) const {
    if (dir_.empty()) return false;
    return saveToFile((fs::path(dir_) / "last_config.ini").string(), cfg);
}

bool ConfigManager::saveProfile(const std::string& name, OverlayConfig& cfg) const {
    if (dir_.empty()) return false;
    std::string clean = sanitizeName(name);
    cfg.activeProfile = clean;
    bool ok1 = saveToFile((fs::path(dir_) / (clean + ".ini")).string(), cfg);
    bool ok2 = saveLastConfig(cfg);
    return ok1 && ok2;
}

bool ConfigManager::loadProfile(const std::string& name, OverlayConfig& cfg) const {
    if (dir_.empty()) return false;
    std::string clean = sanitizeName(name);
    if (!loadFromFile((fs::path(dir_) / (clean + ".ini")).string(), cfg)) {
        return false;
    }
    cfg.activeProfile = clean;
    saveLastConfig(cfg);
    return true;
}

bool ConfigManager::deleteProfile(const std::string& name) const {
    if (dir_.empty()) return false;
    std::string clean = sanitizeName(name);
    std::error_code ec;
    return fs::remove(fs::path(dir_) / (clean + ".ini"), ec);
}

std::vector<std::string> ConfigManager::listProfiles() const {
    std::vector<std::string> profiles;
    if (dir_.empty()) return profiles;
    std::error_code ec;
    if (!fs::exists(dir_, ec)) return profiles;
    for (const auto& entry : fs::directory_iterator(dir_, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".ini") continue;
        std::string stem = entry.path().stem().string();
        if (stem == "last_config") continue;
        profiles.push_back(stem);
    }
    std::sort(profiles.begin(), profiles.end());
    return profiles;
}
