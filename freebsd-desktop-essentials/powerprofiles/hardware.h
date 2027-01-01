#pragma once
#include <QtCore>
#include <signal.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <syslog.h>
using Values = QMap<QByteArray, int>;
struct Hardware {
  bool mock;
  Values original, current, sim;
  QMap<QString, int> policy{
      {"power-saver", 90}, {"balanced", 50}, {"performance", 10}};
  int cap = 0;
  QString error;
  QByteArray fault;
  QMap<QByteArray, QPair<int, int>> limits;
  Hardware(bool test) : mock(test) {
    if (mock) {
      sim = {{"cpu0", 50}, {"cpu1", 50}, {"gpu0", 1100}, {"gpu1", 900}};
      cap = 60;
    } else {
      QSettings cfg("/usr/local/etc/freebsd-power-profiles.conf",
                    QSettings::IniFormat);
      for (auto i = policy.begin(); i != policy.end(); ++i) {
        bool ok;
        i.value() = cfg.value(i.key(), i.value()).toInt(&ok);
        if (!ok)
          i.value() = -1;
      }
      bool ok;
      cap = cfg.value("SaverGpuPercent", 0).toInt(&ok);
      if (!ok || cfg.status() != QSettings::NoError)
        cap = -1;
    }
  }
  bool valid() {
    return policy["power-saver"] <= 100 &&
           policy["power-saver"] > policy["balanced"] &&
           policy["balanced"] > policy["performance"] &&
           policy["performance"] >= 0 && (!cap || (cap >= 55 && cap <= 70));
  }
  static bool writable(QByteArray k) {
    int mib[CTL_MAXNAME] = {CTL_SYSCTL, CTL_SYSCTL_OIDFMT};
    size_t len = CTL_MAXNAME - 2;
    struct {
      unsigned kind;
      char fmt[128];
    } buf{};
    size_t n = sizeof buf;
    return !sysctlnametomib(k, mib + 2, &len) &&
           !sysctl(mib, len + 2, &buf, &n, nullptr, 0) &&
           (buf.kind & CTLFLAG_WR) &&
           (buf.kind & CTLTYPE) ==
               (k.startsWith("dev.") ? CTLTYPE_INT : CTLTYPE_STRING);
  }
  int read(QByteArray k) {
    if (mock)
      return sim.value(k, -1);
    if (k.startsWith("sys.class.")) {
      char b[128] = {};
      size_t n = sizeof b;
      if (sysctlbyname(k, b, &n, nullptr, 0))
        return -1;
      bool ok;
      int v = QByteArray(b, int(n)).split('\0').first().trimmed().toInt(&ok);
      return ok ? v : -1;
    }
    int v;
    size_t n = sizeof v;
    return !sysctlbyname(k, &v, &n, nullptr, 0) && n == sizeof v ? v : -1;
  }
  bool put(QByteArray k, int v) {
    if (mock) {
      if (k == fault)
        return false;
      sim[k] = v;
      return true;
    }
    if (k.startsWith("dev."))
      return !sysctlbyname(k, nullptr, nullptr, &v, sizeof v);
    auto b = QByteArray::number(v);
    return !sysctlbyname(k, nullptr, nullptr, b.data(), b.size());
  }
  bool discover() {
    current.clear();
    limits.clear();
    if (mock) {
      current = sim;
      for (auto k : sim.keys())
        if (k.startsWith("gpu"))
          limits[k] = {100, original.value(k, sim[k])};
    } else {
      for (int i = 0; i < 1024; i++) {
        auto k = "dev.hwpstate_intel." + QByteArray::number(i) + ".epp";
        int v = read(k);
        if (v < 0)
          continue;
        if (!writable(k) || v > 100)
          return false;
        current[k] = v;
      }
      for (int c = 0; c < 16; c++)
        for (int g = 0; g < 8; g++) {
          auto p = "sys.class.drm.card" + QByteArray::number(c) + ".gt.gt" +
                   QByteArray::number(g) + ".rps_";
          auto k = p + "max_freq_mhz";
          int v = read(k);
          if (v < 0)
            continue;
          int lo = read(p + "min_freq_mhz"), hi = read(p + "RP0_freq_mhz");
          if (lo <= 0 || v < lo || hi < v || hi > 100000 || !writable(k)) {
            if (cap)
              return false;
            continue;
          }
          limits[k] = {lo, hi};
          current[k] = v;
        }
    }
    for (auto k : current.keys())
      if (!original.contains(k))
        original[k] = current[k];
    return current.size() > limits.size();
  }
  bool conflict() {
    if (mock)
      return false;
    for (auto path : {"/var/run/powerd.pid", "/var/run/powerdxx.pid"}) {
      QFile f(path);
      if (f.open(QIODevice::ReadOnly)) {
        int p = f.read(32).trimmed().toInt();
        if (p > 1 && !kill(p, 0))
          return true;
      }
    }
    return false;
  }
  bool transact(Values desired, std::function<bool()> commit) {
    Values before = current;
    QList<QByteArray> touched;
    bool success = true;
    for (auto k : desired.keys()) {
      if (before[k] == desired[k])
        continue;
      touched.prepend(k);
      if (!put(k, desired[k])) {
        success = false;
        break;
      }
    }
    for (auto k : desired.keys())
      if (read(k) != desired[k])
        success = false;
    if (success && commit()) {
      current = desired;
      error.clear();
      return true;
    }
    error = "Policy rejected, rollback requested";
    for (auto k : touched)
      if (read(k) != before[k] &&
          (!put(k, before[k]) || read(k) != before[k])) {
        error = "Rollback failed";
        syslog(LOG_CRIT, "Power profile rollback failed");
      }
    return false;
  }
  bool
  apply(QString profile, std::function<bool()> commit = [] { return true; }) {
    if (!valid() || !discover() || conflict()) {
      error = "Missing writable EPP, invalid configuration or competing power "
              "service";
      return false;
    }
    Values desired = current;
    for (auto k : desired.keys()) {
      if (limits.contains(k)) {
        if (!cap)
          continue;
        auto [lo, hi] = limits[k];
        int v = original[k];
        if (profile == "power-saver")
          v = qMin(v, lo + (hi - lo) * cap / 100);
        if (v < lo || v > hi) {
          error = "Incompatible GPU limits";
          return false;
        }
        desired[k] = v;
      } else
        desired[k] =
            profile == "restore" ? original[k] : policy.value(profile, -1);
      if (desired[k] < 0)
        return false;
    }
    return transact(desired, commit);
  }
  QString report() {
    bool ready = discover();
    QJsonObject values;
    for (auto k : current.keys())
      values[QString::fromLatin1(k)] = current[k];
    return QJsonDocument(QJsonObject{{"controls", values},
                                     {"EPP", ready},
                                     {"conflict", conflict()},
                                     {"gpuCapPercent", cap},
                                     {"error", error}})
        .toJson();
  }
};
