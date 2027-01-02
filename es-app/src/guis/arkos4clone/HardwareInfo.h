#pragma once
#ifndef ES_APP_GUIS_ARKOS4CLONE_HARDWAREINFO_H
#define ES_APP_GUIS_ARKOS4CLONE_HARDWAREINFO_H

#include <string>
#include <vector>

namespace HardwareInfo
{
    // CPU
    struct CpuCluster
    {
        std::string policy;                  // cpufreq policy name, e.g. "policy0"
        std::vector<int> cpus;               // logical CPUs in this cluster
        std::string maxFreq;                 // current scaling_max_freq (kHz)
        std::vector<std::string> availableFreqs;
        std::vector<std::string> boostFreqs;   // subset requiring the global boost switch
    };

    int getCpuCoreCount();
    int getOnlineCpuCount();
    std::vector<CpuCluster> getCpuClusters();
    int getOnlineCpuCountForCluster(const CpuCluster& cluster);
    bool setCpuClusterMaxFreq(const std::string& policy, const std::string& freq);
    void setCpuClusterCores(const std::string& policy, int count);
    std::string getCpuMaxFreq();
    void setCpuMaxFreq(const std::string& freq);
    std::vector<std::string> getCpuAvailableFreqs();
    void setCpuCores(int count);

    // One control per cpufreq policy or devfreq device.
    struct GovernorControl
    {
        std::string key;
        std::string node;
        std::string current;
        std::vector<std::string> choices;
        bool apply(const std::string& value) const;
    };

    GovernorControl getGovernorControl(const std::string& device);

    // GPU
    bool hasGpuFreqControl();
    std::string getGpuDevPath();
    std::string getGpuMaxFreq();
    void setGpuMaxFreq(const std::string& freq);
    std::vector<std::string> getGpuAvailableFreqs();

    // DMC
    bool hasDmcFreqControl();
    std::string getDmcMaxFreq();
    std::string dmcFrequencyLabel(const std::string& freq);
    void setDmcMaxFreq(const std::string& freq);
    std::vector<std::string> getDmcAvailableFreqs();

    // ZRAM
    std::string getZramSize();
    bool isZramEnabled();
    std::string getZramCompAlgorithm();
    std::vector<std::string> getAvailableZramAlgorithms();
    std::string getDefaultZramAlgorithm();
    void toggleZram(bool enable, const std::string& size = "1024M", const std::string& compAlgo = "zstd");
    bool isZramAutoStart();
    void toggleZramAutoStart(bool enable, const std::string& size = "1024M", const std::string& compAlgo = "zstd", bool zramEnabled = true);
    void saveZramConfig(const std::string& size, const std::string& compAlgo, bool enabled = true);

    // SD card (device: "mmcblk0" / "mmcblk1")
    std::string getSdCardName(const std::string& device = "mmcblk1");
}

#endif // ES_APP_GUIS_ARKOS4CLONE_HARDWAREINFO_H
