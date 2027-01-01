#pragma once
#include <QtCore>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/un.h>
#include <unistd.h>
using Obj = QJsonObject;
inline QString ip(sockaddr *a) {
  char b[INET6_ADDRSTRLEN];
  if (!a)
    return {};
  if (a->sa_family == AF_INET)
    return inet_ntop(AF_INET, &((sockaddr_in *)a)->sin_addr, b, sizeof b);
  if (a->sa_family == AF_INET6)
    return inet_ntop(AF_INET6, &((sockaddr_in6 *)a)->sin6_addr, b, sizeof b);
  return {};
}
inline QMap<int, QString> gateways() {
  int mib[] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_DUMP, 0};
  size_t n = 0;
  QMap<int, QString> result;
  if (sysctl(mib, 6, nullptr, &n, nullptr, 0) || n > 16 * 1024 * 1024)
    return result;
  QByteArray buf(n, 0);
  if (sysctl(mib, 6, buf.data(), &n, nullptr, 0))
    return result;
  for (size_t off = 0; off + sizeof(rt_msghdr) <= n;) {
    auto r = (rt_msghdr *)(buf.data() + off);
    if (r->rtm_msglen < sizeof *r || off + r->rtm_msglen > n)
      break;
    off += r->rtm_msglen;
    if ((r->rtm_addrs & 3) != 3 || !(r->rtm_flags & RTF_GATEWAY))
      continue;
    auto dst = (sockaddr *)(r + 1);
    if (r->rtm_msglen < sizeof *r + 2 * sizeof(sockaddr_in) ||
        ip(dst) != "0.0.0.0")
      continue;
    auto gw = (sockaddr *)((char *)dst + SA_SIZE(dst));
    if ((char *)gw + sizeof(sockaddr_in) <= buf.data() + off &&
        gw->sa_family == AF_INET)
      result[r->rtm_index] = ip(gw);
  }
  return result;
}
inline QMap<QString, Obj> devices() {
  ifaddrs *list = nullptr;
  QMap<QString, Obj> out;
  if (getifaddrs(&list))
    return out;
  auto routes = gateways();
  for (auto p = list; p; p = p->ifa_next) {
    if (!p->ifa_addr || p->ifa_addr->sa_family != AF_LINK ||
        p->ifa_flags & IFF_LOOPBACK)
      continue;
    auto l = (sockaddr_dl *)p->ifa_addr;
    QString name = p->ifa_name;
    bool wifi = l->sdl_type == IFT_IEEE80211 || name.startsWith("wlan");
    bool vpn = name.startsWith("tun") || name.startsWith("wg");
    if (!wifi && !vpn && l->sdl_type != IFT_ETHER)
      continue;
    auto d = (if_data *)p->ifa_data;
    out[name] = {
        {"name", name},
        {"wifi", wifi},
        {"vpn", vpn},
        {"up", bool(p->ifa_flags & IFF_UP)},
        {"link", d && d->ifi_link_state == LINK_STATE_UP},
        {"mbps", d ? double(d->ifi_baudrate) / 1e6 : 0},
        {"mac", QString(QByteArray(LLADDR(l), l->sdl_alen).toHex(':'))},
        {"gateway", routes.value(l->sdl_index)},
        {"dhcp",
         (QFile::exists("/var/run/dhclient/dhclient." + name + ".pid") ||
          QFile::exists("/var/run/dhclient." + name + ".pid"))}};
  }
  for (auto p = list; p; p = p->ifa_next)
    if (out.contains(p->ifa_name)) {
      auto addr = ip(p->ifa_addr);
      if (!addr.isEmpty()) {
        auto &o = out[p->ifa_name];
        auto a = o["addresses"].toArray();
        a << addr;
        o["addresses"] = a;
      }
    }
  freeifaddrs(list);
  return out;
}
struct Ctrl {
  QTemporaryDir tmp{"/var/run/aquanet.XXXXXX"};
  int fd = -1;
  explicit Ctrl(QString dev) {
    if (!tmp.isValid() ||
        !QRegularExpression("^[a-zA-Z0-9_]+$").match(dev).hasMatch())
      return;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    auto path = "/var/run/wpa_supplicant/" + dev.toLatin1();
    struct stat st{};
    if (lstat(path, &st) || !S_ISSOCK(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & S_IWOTH))
      return;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0)
      return;
    strlcpy(a.sun_path, (tmp.path() + "/c").toLocal8Bit(), sizeof a.sun_path);
    if (!bind(s, (sockaddr *)&a, sizeof a)) {
      strlcpy(a.sun_path, path, sizeof a.sun_path);
      if (!::connect(s, (sockaddr *)&a, sizeof a)) {
        fd = s;
        return;
      }
    }
    close(s);
  }
  ~Ctrl() {
    if (fd >= 0)
      close(fd);
  }
  QByteArray ask(QByteArray cmd) {
    if (fd < 0 || send(fd, cmd, cmd.size(), 0) != cmd.size())
      return {};
    pollfd f{fd, POLLIN, 0};
    if (poll(&f, 1, 1000) <= 0) {
      close(fd);
      fd = -1;
      return {};
    }
    char buf[65536];
    int n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0)
      return {};
    auto r = QByteArray(buf, n);
    if (r.endsWith('\n'))
      r.chop(1);
    return r;
  }
};
inline QByteArray decode(QByteArray s) {
  QByteArray out;
  for (int i = 0; i < s.size(); i++) {
    if (s[i] != '\\' || i + 1 >= s.size()) {
      out += s[i];
      continue;
    }
    char c = s[++i];
    if (c == 'x' && i + 2 < s.size()) {
      auto b = QByteArray::fromHex(s.mid(i + 1, 2));
      if (b.size() == 1) {
        out += b;
        i += 2;
        continue;
      }
    }
    out += c == 'n'   ? '\n'
           : c == 'r' ? '\r'
           : c == 't' ? '\t'
           : c == 'e' ? char(27)
                      : c;
  }
  return out;
}
inline int channel(int f) {
  if (f == 2484)
    return 14;
  if (f >= 2412 && f <= 2472)
    return (f - 2407) / 5;
  if (f >= 5955)
    return (f - 5950) / 5;
  if (f >= 5000)
    return (f - 5000) / 5;
  return 0;
}
inline QJsonArray networks(QByteArray saved, QByteArray scan) {
  QMap<QByteArray, Obj> rows;
  for (auto line : saved.split('\n')) {
    auto t = line.split('\t');
    bool ok;
    int id = t[0].toInt(&ok);
    if (!ok || id < 0 || t.size() < 4)
      continue;
    auto b = decode(t[1]);
    rows[b] = {{"ssid", QString::fromUtf8(b)}, {"id", id}, {"signal", -120}};
  }
  for (auto line : scan.split('\n')) {
    auto t = line.split('\t');
    if (t.size() != 5)
      continue;
    auto b = decode(t[4]);
    if (b.isEmpty())
      continue;
    bool ok;
    int db = t[2].toInt(&ok);
    if (!ok || db <= rows.value(b)["signal"].toInt(-120))
      continue;
    auto &r = rows[b];
    auto flags = t[3];
    int f = t[1].toInt();
    QString sec = flags.contains("EAP")        ? "Enterprise"
                  : flags.contains("SAE")      ? "SAE"
                  : flags.contains("WPA2-PSK") ? "PSK"
                  : flags.contains("WEP") || flags.contains("WPA") ||
                          flags.contains("RSN") || flags.contains("OWE")
                      ? "Unsupported"
                      : "Open";
    r["ssid"] = QString::fromUtf8(b);
    r["hex"] = QString(b.toHex());
    r["security"] = sec;
    r["signal"] = db;
    r["bssid"] = QString(t[0]);
    r["frequency"] = f;
    r["channel"] = channel(f);
  }
  QJsonArray a;
  for (auto v : rows)
    a << v;
  return a;
}
inline bool validJoin(QByteArray ssid, QByteArray key, QString sec) {
  if (ssid.isEmpty() || ssid.size() > 32 || ssid.contains('\0'))
    return false;
  if (sec == "Open")
    return key.isEmpty();
  if ((sec != "PSK" && sec != "SAE") || key.size() < (sec == "PSK" ? 8 : 1) ||
      key.size() > 63)
    return false;
  for (unsigned char c : key)
    if (c < 32 || c == 127 || c == '"' || c == '\\')
      return false;
  return true;
}
template <class Transport> bool choose(Transport &c, QByteArray id) {
  // SELECT_NETWORK disables unrelated profiles. Restore only previously enabled
  // IDs.
  auto previous = c.ask("LIST_NETWORKS");
  if (!previous.startsWith("network id") || previous.size() >= 4000)
    return false;
  QList<QByteArray> enabled;
  bool present = false;
  for (auto line : previous.split('\n')) {
    auto t = line.split('\t');
    bool parsed;
    int num = t[0].toInt(&parsed);
    if (!parsed || num < 0 || t.size() != 4)
      continue;
    auto k = QByteArray::number(num);
    if (k == id)
      present = true;
    else if (!t[3].contains("[DISABLED]") && !t[3].contains("[P2P-PERSISTENT]"))
      enabled << k;
  }
  if (!present || c.ask("SELECT_NETWORK " + id) != "OK")
    return false;
  bool ok = true;
  for (auto k : enabled)
    if (c.ask("ENABLE_NETWORK " + k + " no-connect") != "OK")
      ok = false;
  return ok;
}
template <class Transport>
bool command(Transport &c, QString op, Obj o, QByteArray key) {
  if (op == "scan")
    return c.ask("SCAN") == "OK";
  if (op == "disconnect" || op == "reconnect")
    return c.ask(op.toLatin1().toUpper()) == "OK";
  int num = o["id"].toInt(-1);
  auto id = QByteArray::number(num);
  if (num >= 0) {
    if (op == "forget")
      return c.ask("REMOVE_NETWORK " + id) == "OK";
    if (op == "select")
      return choose(c, id);
    int pr = o["priority"].toInt(-1);
    if (op == "priority" && pr >= 0 && pr <= 999) {
      auto priority = QByteArray::number(pr);
      return c.ask("SET_NETWORK " + id + " priority " + priority) == "OK" &&
             c.ask("GET_NETWORK " + id + " priority") == priority;
    }
  }
  auto ssid = o["ssid"].toString().toUtf8();
  auto sec = o["security"].toString();
  if (op != "join" || !validJoin(ssid, key, sec))
    return false;
  if (sec == "SAE" &&
      !c.ask("GET_CAPABILITY key_mgmt").split(' ').contains("SAE"))
    return false;
  bool ok;
  num = c.ask("ADD_NETWORK").toInt(&ok);
  if (!ok || num < 0)
    return false;
  id = QByteArray::number(num);
  auto set = [&](QByteArray s) {
    return c.ask("SET_NETWORK " + id + " " + s) == "OK";
  };
  if (set("ssid " + ssid.toHex()) && set("scan_ssid 1") &&
      set(sec == "Open"  ? "key_mgmt NONE"
          : sec == "SAE" ? "key_mgmt SAE"
                         : "key_mgmt WPA-PSK") &&
      (sec == "Open" ||
       (set("proto RSN") && (sec != "SAE" || set("ieee80211w 2")) &&
        set((sec == "SAE" ? QByteArray("sae_password ") : QByteArray("psk ")) +
            "\"" + key + "\""))) &&
      choose(c, id))
    return true;
  c.ask("REMOVE_NETWORK " + id);
  return false;
}
