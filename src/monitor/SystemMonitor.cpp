// SPDX-License-Identifier: GPL-3.0-or-later
#include "monitor/SystemMonitor.h"

#include "core/Core.h"

#include <QProcess>
#include <QTimer>

#include <dlfcn.h>

namespace nb {
namespace {

using nvmlReturn_t = int;
struct nvmlUtilization {
    unsigned int gpu;
    unsigned int memory;
    unsigned int encoder;
    unsigned int decoder;
    unsigned int jpeg;
    unsigned int ofa;
};
struct nvmlMemory {
    unsigned long long total;
    unsigned long long free;
    unsigned long long used;
};

} // namespace

SystemMonitor::SystemMonitor(QObject *parent)
    : QObject(parent)
{
    const qint64 total = memoryTotalKb();
    if (total > 0)
        m_memTotalMb = total / 1024;
}

SystemMonitor::~SystemMonitor()
{
    if (m_nvml) {
        auto shutdown = reinterpret_cast<nvmlReturn_t (*)()>(dlsym(m_nvml, "nvmlShutdown"));
        if (shutdown)
            shutdown();
        dlclose(m_nvml);
    }
}

void SystemMonitor::start()
{
    initNvml();
    pollNow();
    auto *timer = new QTimer(this);
    timer->setInterval(1000);
    connect(timer, &QTimer::timeout, this, [this]() { pollNow(); });
    timer->start();
}

void SystemMonitor::initNvml()
{
    if (m_nvmlTried)
        return;
    m_nvmlTried = true;
    m_nvml = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!m_nvml) {
        logWarn(QStringLiteral("monitor"), QStringLiteral("NVML not found: %1").arg(dlerror()));
        m_useSmi = true;
        return;
    }
    auto init = reinterpret_cast<nvmlReturn_t (*)()>(dlsym(m_nvml, "nvmlInit_v2"));
    auto getHandle = reinterpret_cast<nvmlReturn_t (*)(unsigned int, void **)>(
        dlsym(m_nvml, "nvmlDeviceGetHandleByIndex_v2"));
    if (!init || !getHandle || init() != 0) {
        logWarn(QStringLiteral("monitor"), QStringLiteral("NVML init failed, using nvidia-smi"));
        dlclose(m_nvml);
        m_nvml = nullptr;
        m_useSmi = true;
        return;
    }
    void *device = nullptr;
    if (getHandle(0, &device) != 0 || !device) {
        m_useSmi = true;
        return;
    }
    m_device = device;
    auto getName = reinterpret_cast<nvmlReturn_t (*)(void *, char *, unsigned int)>(
        dlsym(m_nvml, "nvmlDeviceGetName"));
    char name[96] = {};
    if (getName && getName(m_device, name, sizeof(name)) == 0)
        m_gpu.name = QString::fromUtf8(name);
    auto getDriver = reinterpret_cast<nvmlReturn_t (*)(char *, unsigned int)>(
        dlsym(m_nvml, "nvmlSystemGetDriverVersion"));
    char driver[64] = {};
    if (getDriver && getDriver(driver, sizeof(driver)) == 0)
        m_gpu.driver = QString::fromUtf8(driver);
    m_gpu.source = QStringLiteral("nvml");
}

bool SystemMonitor::pollNvml()
{
    if (!m_nvml || !m_device)
        return false;
    auto getUtil = reinterpret_cast<nvmlReturn_t (*)(void *, nvmlUtilization *)>(
        dlsym(m_nvml, "nvmlDeviceGetUtilizationRates"));
    auto getMem = reinterpret_cast<nvmlReturn_t (*)(void *, nvmlMemory *)>(
        dlsym(m_nvml, "nvmlDeviceGetMemoryInfo"));
    auto getTemp = reinterpret_cast<nvmlReturn_t (*)(void *, int *, int)>(
        dlsym(m_nvml, "nvmlDeviceGetTemperature"));
    // Encoder utilization is a separate NVML call; nvmlDeviceGetUtilizationRates
    // only reports overall GPU and memory utilization.
    auto getEncUtil = reinterpret_cast<nvmlReturn_t (*)(void *, unsigned int *, unsigned int *)>(
        dlsym(m_nvml, "nvmlDeviceGetEncoderUtilization"));
    if (!getUtil || !getMem)
        return false;
    nvmlUtilization util{};
    nvmlMemory mem{};
    if (getUtil(m_device, &util) != 0 || getMem(m_device, &mem) != 0)
        return false;
    m_gpu.utilization = int(util.gpu);
    m_gpu.encoderUtilization = -1;
    if (getEncUtil) {
        unsigned int encoderUtil = 0;
        unsigned int samplingPeriodMs = 0;
        if (getEncUtil(m_device, &encoderUtil, &samplingPeriodMs) == 0)
            m_gpu.encoderUtilization = int(encoderUtil);
    }
    m_gpu.memoryUsedMb = int(mem.used / (1024 * 1024));
    m_gpu.memoryTotalMb = int(mem.total / (1024 * 1024));
    if (getTemp) {
        int temp = 0;
        if (getTemp(m_device, &temp, 0) == 0)
            m_gpu.temperatureC = temp;
    }
    m_gpu.available = true;
    return true;
}

bool SystemMonitor::pollSmi()
{
    auto query = [](const QString &fields, QStringList *parts) {
        QProcess p;
        p.start(QStringLiteral("nvidia-smi"),
                {QStringLiteral("--query-gpu=") + fields,
                 QStringLiteral("--format=csv,noheader,nounits")});
        if (!p.waitForFinished(900))
            return false;
        const QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        if (out.isEmpty())
            return false;
        *parts = out.split(QLatin1Char(','));
        return true;
    };
    QStringList parts;
    const bool hasEncoder = query(QStringLiteral("name,driver_version,utilization.gpu,"
                                                 "utilization.encoder,memory.used,memory.total,"
                                                 "temperature.gpu"),
                                  &parts) && parts.size() >= 7;
    if (!hasEncoder) {
        // Older nvidia-smi builds do not know utilization.encoder.
        if (!query(QStringLiteral("name,driver_version,utilization.gpu,memory.used,"
                                  "memory.total,temperature.gpu"),
                   &parts) || parts.size() < 6)
            return false;
    }
    m_gpu.name = parts.at(0).trimmed();
    m_gpu.driver = parts.at(1).trimmed();
    m_gpu.utilization = parts.at(2).trimmed().toInt();
    if (hasEncoder) {
        bool encOk = false;
        m_gpu.encoderUtilization = parts.at(3).trimmed().toInt(&encOk);
        if (!encOk)
            m_gpu.encoderUtilization = -1;
        m_gpu.memoryUsedMb = parts.at(4).trimmed().toInt();
        m_gpu.memoryTotalMb = parts.at(5).trimmed().toInt();
        m_gpu.temperatureC = parts.at(6).trimmed().toInt();
    } else {
        m_gpu.encoderUtilization = -1;
        m_gpu.memoryUsedMb = parts.at(3).trimmed().toInt();
        m_gpu.memoryTotalMb = parts.at(4).trimmed().toInt();
        m_gpu.temperatureC = parts.at(5).trimmed().toInt();
    }
    m_gpu.available = true;
    m_gpu.source = QStringLiteral("nvidia-smi");
    return true;
}

void SystemMonitor::pollNow()
{
    m_cpu = cpuUsagePercent();
    const qint64 total = memoryTotalKb();
    const qint64 available = memoryAvailableKb();
    if (total > 0) {
        m_memTotalMb = total / 1024;
        m_memUsedMb = (total - available) / 1024;
        m_memPercent = double(total - available) / double(total) * 100.0;
    }
    if (!pollNvml() && (m_useSmi || !m_gpu.available))
        pollSmi();
    emit updated();
}

} // namespace nb
