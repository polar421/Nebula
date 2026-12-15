// SPDX-License-Identifier: GPL-3.0-or-later
// Cheap system telemetry: CPU and memory from /proc, GPU from NVML (dlopen) or
// nvidia-smi as a fallback. Polling is once per second and allocates nothing.
#pragma once

#include <QObject>
#include <QString>

namespace nb {

struct GpuStats {
    bool available = false;
    int utilization = -1;
    int encoderUtilization = -1;
    int memoryUsedMb = 0;
    int memoryTotalMb = 0;
    int temperatureC = -1;
    QString name;
    QString driver;
    QString source; // "nvml", "nvidia-smi" or empty
};

class SystemMonitor : public QObject {
    Q_OBJECT
    Q_PROPERTY(double cpuPercent READ cpuPercent NOTIFY updated)
    Q_PROPERTY(double memoryPercent READ memoryPercent NOTIFY updated)
    Q_PROPERTY(qint64 memoryUsedMb READ memoryUsedMb NOTIFY updated)
    Q_PROPERTY(qint64 memoryTotalMb READ memoryTotalMb NOTIFY updated)
    Q_PROPERTY(int gpuPercent READ gpuPercent NOTIFY updated)
    Q_PROPERTY(int gpuEncoderPercent READ gpuEncoderPercent NOTIFY updated)
    Q_PROPERTY(int gpuMemoryUsedMb READ gpuMemoryUsedMb NOTIFY updated)
    Q_PROPERTY(int gpuMemoryTotalMb READ gpuMemoryTotalMb NOTIFY updated)
    Q_PROPERTY(int gpuTempC READ gpuTempC NOTIFY updated)
    Q_PROPERTY(QString gpuName READ gpuName NOTIFY updated)
    Q_PROPERTY(QString gpuDriver READ gpuDriver NOTIFY updated)
    Q_PROPERTY(bool gpuAvailable READ gpuAvailable NOTIFY updated)

public:
    explicit SystemMonitor(QObject *parent = nullptr);
    ~SystemMonitor() override;

    void start();
    void pollNow();

    double cpuPercent() const { return m_cpu; }
    double memoryPercent() const { return m_memPercent; }
    qint64 memoryUsedMb() const { return m_memUsedMb; }
    qint64 memoryTotalMb() const { return m_memTotalMb; }
    int gpuPercent() const { return m_gpu.utilization; }
    int gpuEncoderPercent() const { return m_gpu.encoderUtilization; }
    int gpuMemoryUsedMb() const { return m_gpu.memoryUsedMb; }
    int gpuMemoryTotalMb() const { return m_gpu.memoryTotalMb; }
    int gpuTempC() const { return m_gpu.temperatureC; }
    QString gpuName() const { return m_gpu.name; }
    QString gpuDriver() const { return m_gpu.driver; }
    bool gpuAvailable() const { return m_gpu.available; }
    const GpuStats &gpu() const { return m_gpu; }

signals:
    void updated();

private:
    void initNvml();
    bool pollNvml();
    bool pollSmi();

    double m_cpu = 0.0;
    double m_memPercent = 0.0;
    qint64 m_memUsedMb = 0;
    qint64 m_memTotalMb = 0;
    GpuStats m_gpu;
    void *m_nvml = nullptr;
    void *m_device = nullptr;
    bool m_nvmlTried = false;
    bool m_useSmi = false;
};

} // namespace nb
