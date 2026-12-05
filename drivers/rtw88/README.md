# Realtek RTL8822BU

`native/` implements the FreeBSD USB and net80211 driver built as
`if_rtw88_native.ko`. `linuxkpi/` contains the separate RTW88 LinuxKPI
implementation. The native fixes target USB ID `0bda:b812`.
The original FreeBSD overlay paths resolve to these directories.
The imported comparison sources and revisions are listed in
[the import manifest](../../upstream/IMPORT-MANIFEST.md).
