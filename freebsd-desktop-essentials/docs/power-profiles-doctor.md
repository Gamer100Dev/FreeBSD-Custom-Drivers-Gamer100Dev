# Tracing the Plasma power profile

Run `fbsd-powerctl doctor` in a terminal in the active Plasma session as
the desktop user. It checks system and session D-Bus without activating
a stopped daemon, compares XML and runtime property signatures, checks
Polkit switch permission without prompting, and reads EPP and GPU limits.
It exits nonzero for required failures. The legacy name is optional for
PowerDevil 6.8.4. GPU support is optional unless SaverGpuPercent is set.
A pass establishes backend agreement, not whether a popup is open.

If the daemon is absent, check `service fbsdprofiles status` and
`/usr/local/libexec/fbsdprofiles --probe`. Do not run competing power
managers. Check the installed system bus policies and activation files.
After a first installation during an existing session, confirm the
modern name is owned and reload just PowerDevil as the desktop user
with `/usr/local/lib/libexec/org_kde_powerdevil --replace` if the action
is missing. Subsequent daemon restarts should not require this step.

Check `qdbus6 org.kde.Solid.PowerManagement /org/kde/Solid/PowerManagement/Actions/PowerProfile currentProfile`
and repeat with `profileChoices`. Open Power & Battery. Compare the
slider and `fbsd-powerctl get`. If manually testing switches, record the
initial profile and check for holds first. A manual selection releases
holds. Verify the EPP and clock limits with `fbsd-powerctl diagnose`,
then return to the original selection.
