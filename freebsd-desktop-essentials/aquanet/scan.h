#pragma once
#include <QtCore>
#include <net/if.h>
#include <net80211/ieee80211_ioctl.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

// Fail closed for protected BSSes with missing or malformed authentication
// data.
inline QByteArray scanSecurity(QByteArrayView ies, bool privacy) {
  while (ies.size() >= 2) {
    unsigned id = quint8(ies[0]), len = quint8(ies[1]);
    ies = ies.sliced(2);
    if (len > ies.size())
      return "[RSN]";
    auto v = ies.first(len);
    ies = ies.sliced(len);
    if (id == 221 && v.startsWith(QByteArrayView("\x00\x50\xf2\x01", 4)))
      privacy = true;
    if (id != 48)
      continue;
    if (len < 10 || qFromLittleEndian<quint16>(v.data()) != 1)
      return "[RSN]";
    int off = 8 + 4 * qFromLittleEndian<quint16>(v.data() + 6);
    if (off + 2 > v.size())
      return "[RSN]";
    int count = qFromLittleEndian<quint16>(v.data() + off);
    off += 2;
    if (off + 4 * count > v.size())
      return "[RSN]";
    bool psk = false, sae = false;
    for (int j = 0; j < count; j++, off += 4) {
      auto suite = qFromBigEndian<quint32>(v.data() + off);
      psk |= suite == 0x000fac02;
      sae |= suite == 0x000fac08;
    }
    if (psk)
      return "[WPA2-PSK]";
    if (sae)
      return "[SAE]";
    return "[RSN]";
  }
  return privacy || !ies.empty() ? "[RSN]" : "[ESS]";
}
inline QByteArray parseNativeScan(QByteArrayView bytes) {
  QByteArray result;
  while (bytes.size() >= qsizetype(sizeof(ieee80211req_scan_result))) {
    ieee80211req_scan_result r{};
    memcpy(&r, bytes.data(), sizeof r);
    if (r.isr_len < sizeof r || r.isr_len > bytes.size())
      break;
    auto record = bytes.first(r.isr_len);
    bytes = bytes.sliced(r.isr_len);
    int ie = r.isr_ie_off + r.isr_ssid_len + r.isr_meshid_len;
    if (r.isr_ie_off < sizeof r || !r.isr_ssid_len || r.isr_ssid_len > 32 ||
        ie + r.isr_ie_len > record.size())
      continue;
    auto ssid = record.sliced(r.isr_ie_off, r.isr_ssid_len);
    auto flags = scanSecurity(record.sliced(ie, r.isr_ie_len),
                              r.isr_capinfo & IEEE80211_CAPINFO_PRIVACY);
    auto mac = QByteArray(reinterpret_cast<char *>(r.isr_bssid), 6).toHex(':');
    int db = r.isr_noise + r.isr_rssi / 2;
    result += mac + '\t' + QByteArray::number(r.isr_freq) + '\t' +
              QByteArray::number(qBound(-119, db, -1)) + '\t' + flags + '\t';
    for (char c : ssid)
      result += "\\x" + QByteArray(1, c).toHex();
    result += '\n';
  }
  return result;
}
inline QByteArray nativeScan(QString name) {
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return {};
  QByteArray buf(65535, 0);
  ieee80211req req{};
  strlcpy(req.i_name, name.toLatin1(), sizeof req.i_name);
  req.i_type = IEEE80211_IOC_SCAN_RESULTS;
  req.i_data = buf.data();
  req.i_len = buf.size();
  int error = ioctl(fd, SIOCG80211, &req);
  close(fd);
  if (error || req.i_len > buf.size())
    return {};
  return parseNativeScan(QByteArrayView(buf).first(req.i_len));
}
