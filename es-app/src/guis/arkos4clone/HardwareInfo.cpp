#include "guis/arkos4clone/HardwareInfo.h"
#include "guis/arkos4clone/ArkOSUtil.h"
#include "utils/StringUtil.h"
#include "LocaleES.h"

#include <sstream>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <algorithm>
#include <cctype>
#include <glob.h>

namespace HardwareInfo
{

namespace
{
    std::string readSysfs(const std::string& path)
    {
        std::ifstream in(path);
        if (!in)
            return "";
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::string stripWhitespace(std::string value)
    {
        value.erase(std::remove_if(value.begin(), value.end(), ::isspace), value.end());
        return value;
    }

    std::vector<std::string> splitTokens(const std::string& value)
    {
        std::vector<std::string> tokens;
        std::istringstream stream(value);
        std::string token;
        while (stream >> token)
            tokens.push_back(token);
        return tokens;
    }

    std::vector<int> parseCpuList(std::string value)
    {
        std::replace(value.begin(), value.end(), ',', ' ');
        std::vector<int> cpus;
        for (const auto& token : splitTokens(value))
        {
            const size_t dash = token.find('-');
            if (dash == std::string::npos)
            {
                char* end = nullptr;
                long cpu = std::strtol(token.c_str(), &end, 10);
                if (end && *end == '\0')
                    cpus.push_back((int)cpu);
                continue;
            }

            char* end = nullptr;
            long first = std::strtol(token.substr(0, dash).c_str(), &end, 10);
            if (!end || *end != '\0')
                continue;
            long last = std::strtol(token.substr(dash + 1).c_str(), &end, 10);
            if (!end || *end != '\0')
                continue;
            for (long cpu = first; cpu <= last; cpu++)
                cpus.push_back((int)cpu);
        }

        std::sort(cpus.begin(), cpus.end());
        cpus.erase(std::unique(cpus.begin(), cpus.end()), cpus.end());
        return cpus;
    }

    int policyIndex(const std::string& policy)
    {
        if (policy.compare(0, 6, "policy") == 0)
            return atoi(policy.c_str() + 6);
        return 0;
    }

    std::vector<std::string> readFrequencyList(const std::string& dir)
    {
        std::vector<std::string> freqs = splitTokens(readSysfs(dir + "/scaling_available_frequencies"));
        if (!freqs.empty())
            return freqs;

        // Fallback for older kernels that only expose time_in_state/stats.
        std::istringstream stream(readSysfs(dir + "/stats/time_in_state"));
        std::string line;
        while (std::getline(stream, line))
        {
            std::istringstream row(line);
            std::string freq;
            if (row >> freq)
                freqs.push_back(freq);
        }
        return freqs;
    }

    std::string cpuOnlinePath(int cpu)
    {
        return "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/online";
    }

    bool isCpuOnline(int cpu)
    {
        const std::string value = stripWhitespace(readSysfs(cpuOnlinePath(cpu)));
        // cpu0 (and kernels without CPU hotplug) have no online file and are always on.
        return value.empty() || value == "1";
    }
}

int getCpuCoreCount()
{
    glob_t matches;
    int count = 0;
    if (glob("/sys/devices/system/cpu/cpu[0-9]*", GLOB_ONLYDIR, nullptr, &matches) == 0)
        count = (int)matches.gl_pathc;
    globfree(&matches);
    return count;
}

int getOnlineCpuCount()
{
    std::vector<int> online = parseCpuList(readSysfs("/sys/devices/system/cpu/online"));
    if (!online.empty())
        return (int)online.size();

    int count = 0;
    int total = getCpuCoreCount();
    for (int i = 0; i < total; i++)
    {
        if (isCpuOnline(i))
            count++;
    }
    return count;
}

std::vector<CpuCluster> getCpuClusters()
{
    struct IndexedCluster
    {
        int index;
        CpuCluster cluster;
    };

    std::vector<IndexedCluster> indexed;
    glob_t matches;
    if (glob("/sys/devices/system/cpu/cpufreq/policy*", GLOB_ONLYDIR, nullptr, &matches) == 0)
    {
        for (size_t i = 0; i < matches.gl_pathc; i++)
        {
            const std::string dir = matches.gl_pathv[i];
            const size_t slash = dir.find_last_of('/');
            const std::string policy = slash == std::string::npos ? dir : dir.substr(slash + 1);

            CpuCluster cluster;
            cluster.policy = policy;
            cluster.cpus = parseCpuList(readSysfs(dir + "/related_cpus"));
            if (cluster.cpus.empty())
                cluster.cpus = parseCpuList(readSysfs(dir + "/affected_cpus"));
            if (cluster.cpus.empty())
                cluster.cpus.push_back(policyIndex(policy));

            cluster.availableFreqs = readFrequencyList(dir);
            cluster.maxFreq = stripWhitespace(readSysfs(dir + "/scaling_max_freq"));
            if (cluster.maxFreq.empty())
                cluster.maxFreq = stripWhitespace(readSysfs(dir + "/cpuinfo_max_freq"));

            indexed.push_back({ policyIndex(policy), cluster });
        }
    }
    globfree(&matches);

    // Fallback for kernels without /sys/devices/system/cpu/cpufreq/policy*.
    if (indexed.empty() && !stripWhitespace(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_frequencies")).empty())
    {
        CpuCluster cluster;
        cluster.policy = "";
        const int total = getCpuCoreCount();
        for (int i = 0; i < total; i++)
            cluster.cpus.push_back(i);
        if (cluster.cpus.empty())
            cluster.cpus.push_back(0);
        cluster.availableFreqs = readFrequencyList("/sys/devices/system/cpu/cpu0/cpufreq");
        cluster.maxFreq = stripWhitespace(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq"));
        indexed.push_back({ 0, cluster });
    }

    std::sort(indexed.begin(), indexed.end(), [](const IndexedCluster& a, const IndexedCluster& b) {
        return a.index < b.index;
    });

    std::vector<CpuCluster> clusters;
    clusters.reserve(indexed.size());
    for (auto& entry : indexed)
        clusters.push_back(std::move(entry.cluster));
    return clusters;
}

int getOnlineCpuCountForCluster(const CpuCluster& cluster)
{
    int count = 0;
    for (int cpu : cluster.cpus)
    {
        if (isCpuOnline(cpu))
            count++;
    }
    return count;
}

void setCpuClusterMaxFreq(const std::string& policy, const std::string& freq)
{
    if (freq.empty())
        return;

    if (!policy.empty())
    {
        if (policy.compare(0, 6, "policy") != 0)
            return;
        for (size_t i = 6; i < policy.size(); i++)
        {
            if (!std::isdigit((unsigned char)policy[i]))
                return;
        }
        ArkOSUtil::executeCommand("echo " + freq + " | sudo tee /sys/devices/system/cpu/cpufreq/" + policy + "/scaling_max_freq >/dev/null 2>&1");
        return;
    }

    for (const auto& cluster : getCpuClusters())
    {
        if (cluster.policy != policy)
            continue;
        for (int cpu : cluster.cpus)
            ArkOSUtil::executeCommand("echo " + freq + " | sudo tee /sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/scaling_max_freq >/dev/null 2>&1");
        return;
    }
    ArkOSUtil::executeCommand("echo " + freq + " | sudo tee /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq >/dev/null 2>&1");
}

void setCpuClusterCores(const std::string& policy, int count)
{
    for (const auto& cluster : getCpuClusters())
    {
        if (cluster.policy != policy)
            continue;

        const int total = (int)cluster.cpus.size();
        if (total <= 1)
            return;
        count = std::max(1, std::min(count, total));

        // Enable first so a cluster never ends up without an online CPU.
        for (int i = 0; i < total; i++)
        {
            const int cpu = cluster.cpus[i];
            const int state = i < count ? 1 : 0;
            if (cpu == 0 && state == 0)
                continue;
            ArkOSUtil::executeCommand("echo " + std::to_string(state) + " | sudo tee " + cpuOnlinePath(cpu) + " >/dev/null 2>&1");
        }
        return;
    }
}

std::string getCpuGovernor()
{
    const auto clusters = getCpuClusters();
    if (!clusters.empty() && !clusters.front().policy.empty())
        return stripWhitespace(readSysfs("/sys/devices/system/cpu/cpufreq/" + clusters.front().policy + "/scaling_governor"));
    return stripWhitespace(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"));
}

void setCpuGovernor(const std::string& governor)
{
    if (governor.empty())
        return;

    const auto clusters = getCpuClusters();
    for (const auto& cluster : clusters)
    {
        if (!cluster.policy.empty())
            ArkOSUtil::executeCommand("echo " + governor + " | sudo tee /sys/devices/system/cpu/cpufreq/" + cluster.policy + "/scaling_governor >/dev/null 2>&1");
        else
        {
            for (int cpu : cluster.cpus)
                ArkOSUtil::executeCommand("echo " + governor + " | sudo tee /sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/scaling_governor >/dev/null 2>&1");
        }
    }
}

std::string getCpuMaxFreq()
{
    const auto clusters = getCpuClusters();
    if (!clusters.empty())
        return clusters.front().maxFreq;
    return stripWhitespace(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq"));
}

void setCpuMaxFreq(const std::string& freq)
{
    const auto clusters = getCpuClusters();
    if (clusters.empty())
    {
        ArkOSUtil::executeCommand("echo " + freq + " | sudo tee /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq >/dev/null 2>&1");
        return;
    }

    for (const auto& cluster : clusters)
    {
        if (cluster.availableFreqs.empty() ||
            std::find(cluster.availableFreqs.begin(), cluster.availableFreqs.end(), freq) != cluster.availableFreqs.end())
            setCpuClusterMaxFreq(cluster.policy, freq);
    }
}

std::vector<std::string> getCpuAvailableFreqs()
{
    const auto clusters = getCpuClusters();
    if (!clusters.empty())
        return clusters.front().availableFreqs;
    return splitTokens(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_frequencies"));
}

std::vector<std::string> getAvailableGovernors()
{
    const auto clusters = getCpuClusters();
    if (!clusters.empty() && !clusters.front().policy.empty())
        return splitTokens(readSysfs("/sys/devices/system/cpu/cpufreq/" + clusters.front().policy + "/scaling_available_governors"));
    return splitTokens(readSysfs("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors"));
}

void setCpuCores(int count)
{
    int totalCores = getCpuCoreCount();
    // Enable all cores first
    for (int i = 0; i < totalCores; i++)
    {
        ArkOSUtil::executeCommand("echo 1 | sudo tee /sys/devices/system/cpu/cpu" + std::to_string(i) + "/online >/dev/null 2>&1");
    }
    // Disable cores beyond count (keep cpu0 always on)
    for (int i = count; i < totalCores; i++)
    {
        ArkOSUtil::executeCommand("echo 0 | sudo tee /sys/devices/system/cpu/cpu" + std::to_string(i) + "/online >/dev/null 2>&1");
    }
}

bool hasGpuFreqControl()
{
    std::string result = ArkOSUtil::executeCommand("ls -d /sys/class/devfreq/*gpu* 2>/dev/null | head -1");
    return !Utils::String::trim(result).empty();
}

std::string getGpuDevPath()
{
    std::string result = ArkOSUtil::executeCommand("ls -d /sys/class/devfreq/*gpu* 2>/dev/null | head -1");
    // executeCommand() 不剥换行, 直接拼路径会变成 "...gpu\n/available_frequencies"
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    if (result.empty())
        return "";
    return result + "/";
}

std::string getGpuMaxFreq()
{
    std::string gpuPath = getGpuDevPath();
    if (gpuPath.empty()) return "";
    std::string result = ArkOSUtil::executeCommand("cat " + gpuPath + "max_freq 2>/dev/null");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    return result;
}

void setGpuMaxFreq(const std::string& freq)
{
    std::string gpuPath = getGpuDevPath();
    if (gpuPath.empty()) return;
    ArkOSUtil::executeCommand("echo " + freq + " | sudo tee " + gpuPath + "max_freq >/dev/null 2>&1");
}

std::vector<std::string> getGpuAvailableFreqs()
{
    std::string gpuPath = getGpuDevPath();
    if (gpuPath.empty()) return {};
    std::string result = ArkOSUtil::executeCommand("cat " + gpuPath + "available_frequencies 2>/dev/null");
    std::vector<std::string> freqs;
    std::istringstream stream(result);
    std::string freq;
    while (stream >> freq) {
        freq.erase(std::remove_if(freq.begin(), freq.end(), ::isspace), freq.end());
        if (!freq.empty()) freqs.push_back(freq);
    }
    return freqs;
}

static std::string dmcDevPath()
{
    std::string result = ArkOSUtil::executeCommand("ls -d /sys/class/devfreq/*dmc* 2>/dev/null | head -1");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    if (result.empty())
        return "";
    return result + "/";
}

bool hasDmcFreqControl()
{
    std::string result = ArkOSUtil::executeCommand("ls -d /sys/class/devfreq/*dmc* 2>/dev/null | head -1");
    return !Utils::String::trim(result).empty();
}

std::string getDmcMaxFreq()
{
    std::string result = ArkOSUtil::executeCommand("cat " + dmcDevPath() + "max_freq 2>/dev/null");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    return result;
}

void setDmcMaxFreq(const std::string& freq)
{
    ArkOSUtil::executeCommand("echo " + freq + " | sudo tee " + dmcDevPath() + "max_freq >/dev/null 2>&1");
}

std::vector<std::string> getDmcAvailableFreqs()
{
    std::string result = ArkOSUtil::executeCommand("cat " + dmcDevPath() + "available_frequencies 2>/dev/null");
    std::vector<std::string> freqs;
    std::istringstream stream(result);
    std::string freq;
    while (stream >> freq) {
        freq.erase(std::remove_if(freq.begin(), freq.end(), ::isspace), freq.end());
        if (!freq.empty()) freqs.push_back(freq);
    }
    return freqs;
}

// A value from /etc/zram.conf, the settings zram-setup.sh applies at boot.
// Older builds wrote the file with "echo -e" through dash, leaving "-e " on
// the first line.
static std::string getZramConfValue(const std::string& key)
{
    std::string result = ArkOSUtil::executeCommand(
        "sed -n 's/^\\(-e \\)\\{0,1\\}" + key + "=//p' /etc/zram.conf 2>/dev/null | head -n 1");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    return result;
}

std::string getZramSize()
{
    std::string result = ArkOSUtil::executeCommand("cat /sys/block/zram0/disksize 2>/dev/null");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    // zram is off: show the saved size, not the default
    if (result.empty() || result == "0")
        result = getZramConfValue("SIZE");
    if (result.empty()) return "0";
    long size = atol(result.c_str());
    // Convert to MB
    long mb = size / (1024 * 1024);
    return std::to_string(mb) + "M";
}

bool isZramEnabled()
{
    std::string result = ArkOSUtil::executeCommand("grep -q '^/dev/zram0' /proc/swaps 2>/dev/null && echo yes || echo no");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    return result == "yes";
}

std::string getZramCompAlgorithm()
{
    // zram is off: show the saved algorithm if this kernel has it
    if (!isZramEnabled()) {
        std::string saved = getZramConfValue("ALGORITHM");
        std::vector<std::string> algos = getAvailableZramAlgorithms();
        if (std::find(algos.begin(), algos.end(), saved) != algos.end())
            return saved;
    }

    std::string result = ArkOSUtil::executeCommand("cat /sys/block/zram0/comp_algorithm 2>/dev/null");
    // Parse current algorithm from format like "[lzo] lz4 lz4hc zstd"
    size_t start = result.find('[');
    size_t end = result.find(']');
    if (start != std::string::npos && end != std::string::npos && end > start) {
        return result.substr(start + 1, end - start - 1);
    }
    return getDefaultZramAlgorithm();
}

std::vector<std::string> getAvailableZramAlgorithms()
{
    std::vector<std::string> algos;
    std::string result = ArkOSUtil::executeCommand("cat /sys/block/zram0/comp_algorithm 2>/dev/null");
    // Parse format like "[lzo] lz4 lz4hc zstd"
    std::string current;
    for (size_t i = 0; i < result.size(); i++) {
        char c = result[i];
        if (c == '[' || c == ']') continue;
        if (c == ' ' || c == '\n' || c == '\t') {
            if (!current.empty()) {
                algos.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }
    if (!current.empty()) {
        algos.push_back(current);
    }
    return algos;
}

// The preferred algorithm this kernel has: 5.10 has zstd, the 4.4 kernel
// only lzo.
std::string getDefaultZramAlgorithm()
{
    std::vector<std::string> algos = getAvailableZramAlgorithms();
    for (const char* a : {"lz4", "zstd", "lzo-rle", "lzo"}) {
        if (std::find(algos.begin(), algos.end(), a) != algos.end())
            return a;
    }
    return algos.empty() ? "lzo" : algos.front();
}

// Parse a menu size ("512M", "2G", or raw bytes) into bytes. The old code
// only listed 128/256/512/1024M and silently fell back to 512M for 2048M.
static long zramSizeToBytes(const std::string& size)
{
    if (size.empty())
        return 512L * 1024 * 1024;
    char* end = nullptr;
    long v = std::strtol(size.c_str(), &end, 10);
    if (v <= 0)
        return 512L * 1024 * 1024;
    if (end && (*end == 'M' || *end == 'm'))
        return v * 1024L * 1024L;
    if (end && (*end == 'G' || *end == 'g'))
        return v * 1024L * 1024L * 1024L;
    if (size.find_first_of("MmGg") == std::string::npos && v > 1024L * 1024L)
        return v; // already bytes
    return v * 1024L * 1024L;
}

void toggleZram(bool enable, const std::string& size, const std::string& compAlgo)
{
    if (enable) {
        // Disable first if already enabled
        ArkOSUtil::executeCommand("sudo swapoff /dev/zram0 2>/dev/null || true");
        // Reset zram
        ArkOSUtil::executeCommand("echo 1 | sudo tee /sys/block/zram0/reset >/dev/null 2>&1");

        // Set compression algorithm (must be set after reset, before disksize)
        ArkOSUtil::executeCommand("echo " + compAlgo + " | sudo tee /sys/block/zram0/comp_algorithm >/dev/null 2>&1");

        // Convert size string (e.g., "512M", "2G") to bytes
        long bytes = zramSizeToBytes(size);

        // Set size in bytes
        ArkOSUtil::executeCommand("echo " + std::to_string(bytes) + " | sudo tee /sys/block/zram0/disksize >/dev/null 2>&1");
        // Create swap and enable
        ArkOSUtil::executeCommand("sudo mkswap /dev/zram0 >/dev/null 2>&1");
        ArkOSUtil::executeCommand("sudo swapon -p 5 /dev/zram0 >/dev/null 2>&1");
    } else {
        ArkOSUtil::executeCommand("sudo swapoff /dev/zram0 2>/dev/null || true");
        ArkOSUtil::executeCommand("echo 1 | sudo tee /sys/block/zram0/reset >/dev/null 2>&1 || true");
    }
}

void saveZramConfig(const std::string& size, const std::string& compAlgo, bool enabled)
{
    long bytes = zramSizeToBytes(size);

    // printf, not "echo -e": the command runs through /bin/sh (dash), whose
    // echo has no -e and writes it into the file.
    std::string cmd = "printf 'ENABLED=" + std::string(enabled ? "1" : "0") +
                      "\\nALGORITHM=" + compAlgo +
                      "\\nSIZE=" + std::to_string(bytes) +
                      "\\n' | sudo tee /etc/zram.conf >/dev/null 2>&1";
    ArkOSUtil::executeCommand(cmd);
}

bool isZramAutoStart()
{
    std::string result = ArkOSUtil::executeCommand("systemctl is-enabled zram-swap.service 2>/dev/null");
    result.erase(std::remove_if(result.begin(), result.end(), ::isspace), result.end());
    return result == "enabled";
}

void toggleZramAutoStart(bool enable, const std::string& size, const std::string& compAlgo, bool zramEnabled)
{
    if (enable) {
        saveZramConfig(size, compAlgo, zramEnabled);
        ArkOSUtil::executeCommand("sudo systemctl enable zram-swap.service 2>/dev/null || true");
    } else {
        ArkOSUtil::executeCommand("sudo systemctl disable zram-swap.service 2>/dev/null || true");
    }
}

std::string getSdCardName(const std::string& device)
{
    // Manufacturer name from sysfs, falling back to the CID prefix on
    // controllers that do not expose device/name.
    std::string name = ArkOSUtil::executeCommand("cat /sys/block/" + device + "/device/name 2>/dev/null");
    name.erase(std::remove_if(name.begin(), name.end(), ::isspace), name.end());
    if (name.empty()) {
        name = ArkOSUtil::executeCommand("cat /sys/block/" + device + "/device/cid 2>/dev/null | cut -c1-8");
        name.erase(std::remove_if(name.begin(), name.end(), ::isspace), name.end());
    }
    return name.empty() ? _("UNKNOWN") : name;
}

}
