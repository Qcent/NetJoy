# Changelog

## [3.1.0.0] - 2026-12-21
### Notes
- Huge thanks to Vatostm, who in their never-ending need for speed, wound up contributing basically all of this update.
- Also I've decided to add a changelog...

### Added
- High-resolution deadline-based pacing for more accurate and consistent update rates. (Vatostm)
- New option [-w,--nowan] for JoyReciever++ and tUI. This will prevent resolving the WAN IP address.

### Improved
- Reworked sender pacing to use high-resolution Windows waitable timers and absolute deadlines, reducing timing drift. (Vatostm)
- Terminal UI logic/redraws now run at approximately 60fps, independently of network packet frequency. (Vatostm)
- Improved DS4 HID reading by reusing an overlapped read event instead of repeatedly creating and closing events. (Vatostm)
- Improved UDP receive handling by discarding stale queued reports and processing the newest available report. (Vatostm)
- Improved queued UDP datagram size reporting using `FIONREAD`. (Vatostm)
- FPS updates locked to twice per second. Latency updates locked to five times per second. *nod to Vatostm
- Multiple LAN IP addresses can now be displayed while waiting for a connection 

### Fixed
- Corrected signal-packet handling in JoyReceiver++, where 20-byte signal packets could be truncated into a 12-byte buffer in XBOX mode 
and incorrectly processed as controller reports. (Vatostm)

### Compatibility
- Fully compatible with all 3.x versions


## [3.0.x.x] - and below
- check the commits cause no changelogs exist