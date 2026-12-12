# Orosi sound scheme

Owner's own sounds, delivered to Leeway Open Software for Orosi on 2026-12-12
(owner asset folder `orosi-sounds-2026-12-12`). Orosi original work: no third-party
audio. Installed to `%SystemRoot%\media` and registered as the "Orosi" sound scheme
(`HKCU\AppEvents\Schemes\Apps\.Default\<event>\.Default` in `boot/bootdata/hivedef.inf`).
Only the startup sound is active by default (`SystemStart\.Current`); every other event
keeps its file in the scheme and an empty `.Current`, so the user turns it on from
Control Panel > Sound.

| File | Event | Owner original | Modification |
|---|---|---|---|
| Orosi startup.wav | SystemStart (active); also WAVE 5080 in imageres.dll | orosi startup.wav | none (copy) |
| Orosi login.wav | WindowsLogon | login.wav | none (copy) |
| Orosi shutdown -logoff.wav | WindowsLogoff, SystemExit | shutdown -logoff.wav | none (copy) |
| Orosi uac.wav | WindowsUAC | uac.wav | none (copy) |
| Orosi critical stop.wav | SystemHand | critical stop.wav | none (copy) |
| Orosi connect.wav | DeviceConnect | connect.mp3 | MP3 decoded to PCM WAV |
| Orosi disconnect.wav | DeviceDisconnect | disconnect.mp3 | MP3 decoded to PCM WAV |
| Orosi error device.wav | DeviceFail | error device.mp3 | MP3 decoded to PCM WAV |
| Orosi information.wav | SystemAsterisk | information.mp3 | MP3 decoded to PCM WAV |
| Orosi warning.wav | SystemExclamation | warning.mp3 | MP3 decoded to PCM WAV |
| Orosi change sesion.wav | WindowsUnlock | change sesion.mp3 | MP3 decoded to PCM WAV |

Decoding: `ffmpeg -i <in>.mp3 -map_metadata -1 -fflags +bitexact -c:a pcm_s16le -ar 48000 -ac 2 <out>.wav`
(48 kHz stereo 16-bit, the source rate and channels; the encoder padding is trimmed, so each
file has the source's exact length: 2.000 s, Unlock 4.000 s). PlaySound plays PCM WAV, not MP3.
The owner originals stay untouched in the owner asset folder.
