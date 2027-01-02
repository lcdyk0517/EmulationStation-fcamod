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
#include <unistd.h>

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

    const std::string boostPath = "/sys/devices/system/cpu/cpufreq/boost";

    bool writeCpuValue(const std::string& path, const std::string& value)
    {
        if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
            return false;

        const std::string cmd = "echo " + value + " | sudo -n tee '" + path + "' >/dev/null";
        if (std::system(cmd.c_str()) != 0)
            return false;

        // Frequency QoS updates are applied by a kernel work item.
        for (int i = 0; i < 20; ++i)
        {
            if (stripWhitespace(readSysfs(path)) == value)
                return true;
            usleep(5000);
        }
        return false;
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
            // A global toggle would also reset limits on other policies.
            if (matches.gl_pathc == 1 && !stripWhitespace(readSysfs(boostPath)).empty())
            {
                cluster.boostFreqs = splitTokens(readSysfs(dir + "/scaling_boost_frequencies"));
                for (const auto& freq : cluster.boostFreqs)
                {
                    if (std::find(cluster.availableFreqs.begin(), cluster.availableFreqs.end(), freq) == cluster.availableFreqs.end())
                        cluster.availableFreqs.push_back(freq);
                }
            }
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

bool setCpuClusterMaxFreq(const std::string& policy, const std::string& freq)
{
    if (freq.empty() || freq.find_first_not_of("0123456789") != std::string::npos)
        return false;

    if (policy.empty())
    {
        // Older kernels expose only the per-CPU paths.
        bool ok = true;
        for (int cpu = 0; cpu < getCpuCoreCount(); ++cpu)
            if (isCpuOnline(cpu))
                ok &= writeCpuValue("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/scaling_max_freq", freq);
        return ok;
    }
    if (policy.compare(0, 6, "policy") != 0 || policy.size() == 6 ||
        policy.find_first_not_of("0123456789", 6) != std::string::npos)
        return false;

    const std::string maxPath = "/sys/devices/system/cpu/cpufreq/" + policy + "/scaling_max_freq";
    for (const auto& cluster : getCpuClusters())
    {
        if (cluster.policy != policy)
            continue;
        if (std::find(cluster.availableFreqs.begin(), cluster.availableFreqs.end(), freq) == cluster.availableFreqs.end())
            return false;
        if (cluster.boostFreqs.empty())
            return writeCpuValue(maxPath, freq);

        const bool turbo = std::find(cluster.boostFreqs.begin(), cluster.boostFreqs.end(), freq) != cluster.boostFreqs.end();
        const std::string original = stripWhitespace(readSysfs(boostPath));
        const std::string target = turbo ? "1" : "0";
        if (original != "0" && original != "1")
            return false;

        // Switching boost changes the policy limit. Always set the requested
        // cap afterwards, including when leaving boost for a lower stock OPP.
        if (original != target && !writeCpuValue(boostPath, target))
            return false;
        if (writeCpuValue(maxPath, freq))
            return true;

        // A failed overclock must never leave boost enabled by this request.
        if (original == "0" && turbo)
            writeCpuValue(boostPath, "0");
        if (original == "0" || turbo)
            writeCpuValue(maxPath, cluster.maxFreq);
        return false;
    }
    return false;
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
        writeCpuValue("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", freq);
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

static std::string devfreqPath(const char* pattern)
{
    glob_t matches = {};
    std::string path;
    if (glob(pattern, GLOB_ONLYDIR, nullptr, &matches) == 0 && matches.gl_pathc)
        path = std::string(matches.gl_pathv[0]) + "/";
    globfree(&matches);
    return path;
}

std::string getGpuDevPath()
{
    auto path = devfreqPath("/sys/class/devfreq/*gpu*");
    return path.empty() ? devfreqPath("/sys/class/devfreq/mali-utgard*") : path;
}

static std::string dmcDevPath()
{
    auto path = devfreqPath("/sys/class/devfreq/*dmc*");
    return path.empty() ? devfreqPath("/sys/class/devfreq/*.memory-controller") : path;
}

GovernorControl getGovernorControl(const std::string& device)
{
    GovernorControl control;
    control.key = "Governor." + (device.empty() ? "cpu" : device);
    std::string prefix;
    if (device == "gpu" || device == "dmc")
        prefix = device == "gpu" ? getGpuDevPath() : dmcDevPath();
    else if (device.empty())
        prefix = "/sys/devices/system/cpu/cpu0/cpufreq/scaling_";
    else if (device.compare(0, 6, "policy") == 0 && device.size() > 6 &&
             device.find_first_not_of("0123456789", 6) == std::string::npos)
        prefix = "/sys/devices/system/cpu/cpufreq/" + device + "/scaling_";
    if (prefix.empty())
        return control;

    control.node = prefix + "governor";
    control.current = stripWhitespace(readSysfs(control.node));
    control.choices = splitTokens(readSysfs(prefix + "available_governors"));
    // devfreq advertises all registered governors. sunxi_actmon requires DMC private data.
    if (device == "gpu")
        control.choices.erase(std::remove(control.choices.begin(), control.choices.end(),
                                          "sunxi_actmon"), control.choices.end());
    return control;
}

bool GovernorControl::apply(const std::string& value) const
{
    if (value.empty() || std::find(choices.begin(), choices.end(), value) == choices.end())
        return false;
    if (stripWhitespace(readSysfs(node)) == value)
        return true;

    // Quote the sysfs node and the kernel-provided governor name as literal arguments.
    if (node.empty() || node.find('\'') != std::string::npos || value.find('\'') != std::string::npos)
        return false;
    const std::string cmd = "echo '" + value + "' | sudo -n tee '" + node + "' >/dev/null";
    return std::system(cmd.c_str()) == 0 && stripWhitespace(readSysfs(node)) == value;
}

bool hasGpuFreqControl()
{
    return !getGpuDevPath().empty();
}

std::string getGpuMaxFreq()
{
    const auto path = getGpuDevPath();
    return path.empty() ? "" : stripWhitespace(readSysfs(path + "max_freq"));
}

void setGpuMaxFreq(const std::string& freq)
{
    const auto path = getGpuDevPath();
    if (!path.empty() && !freq.empty() && freq.find_first_not_of("0123456789") == std::string::npos)
        ArkOSUtil::executeCommand("echo " + freq + " | sudo -n tee " + path + "max_freq >/dev/null 2>&1");
}

std::vector<std::string> getGpuAvailableFreqs()
{
    const auto path = getGpuDevPath();
    if (path.empty()) return {};
    return splitTokens(readSysfs(path + "available_frequencies"));
}

bool hasDmcFreqControl()
{
    return !dmcDevPath().empty();
}

std::string dmcFrequencyLabel(const std::string& freq)
{
    // The A33 MBUS devfreq node reports the half-rate controller clock.
    // Keep the untouched sysfs value as the option ID for all writes.
    auto path = dmcDevPath();
    auto hz = std::strtoull(freq.c_str(), nullptr, 10);
    if (!path.empty() && readSysfs(path + "device/of_node/compatible").find("allwinner,sun8i-a33-mbus") != std::string::npos)
        hz *= 2;
    const auto tenths = (hz + 50000) / 100000;
    std::string label = std::to_string(tenths / 10);
    if (tenths % 10)
        label += "." + std::to_string(tenths % 10);
    return label + " MHz";
}

std::string getDmcMaxFreq()
{
    const auto path = dmcDevPath();
    return path.empty() ? "" : stripWhitespace(readSysfs(path + "max_freq"));
}

void setDmcMaxFreq(const std::string& freq)
{
    const auto path = dmcDevPath();
    if (!path.empty() && !freq.empty() && freq.find_first_not_of("0123456789") == std::string::npos)
        ArkOSUtil::executeCommand("echo " + freq + " | sudo -n tee " + path + "max_freq >/dev/null 2>&1");
}

std::vector<std::string> getDmcAvailableFreqs()
{
    const auto path = dmcDevPath();
    if (path.empty()) return {};
    return splitTokens(readSysfs(path + "available_frequencies"));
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
