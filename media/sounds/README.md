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
| Orosi_Startup.wav | SystemStart (active) | orosi startup.wav | none (copy) |
| Orosi_Logon.wav | WindowsLogon | login.wav | none (copy) |
| Orosi_Logoff.wav | WindowsLogoff, SystemExit | shutdown -logoff.wav | none (copy) |
| Orosi_User_Account_Control.wav | WindowsUAC | uac.wav | none (copy) |
| Orosi_Critical_Stop.wav | SystemHand | critical stop.wav | none (copy) |
| Orosi_Hardware_Insert.wav | DeviceConnect | connect.mp3 | MP3 decoded to PCM WAV |
| Orosi_Hardware_Remove.wav | DeviceDisconnect | disconnect.mp3 | MP3 decoded to PCM WAV |
| Orosi_Hardware_Fail.wav | DeviceFail | error device.mp3 | MP3 decoded to PCM WAV |
| Orosi_Information.wav | SystemAsterisk | information.mp3 | MP3 decoded to PCM WAV |
| Orosi_Warning.wav | SystemExclamation | warning.mp3 | MP3 decoded to PCM WAV |
| Orosi_Unlock.wav | WindowsUnlock | change sesion.mp3 | MP3 decoded to PCM WAV |

Decoding: `ffmpeg -i <in>.mp3 -map_metadata -1 -fflags +bitexact -c:a pcm_s16le -ar 48000 -ac 2 <out>.wav`
(48 kHz stereo 16-bit, the source rate and channels; the encoder padding is trimmed, so each
file has the source's exact length: 2.000 s, Unlock 4.000 s). PlaySound plays PCM WAV, not MP3.
The owner originals stay untouched in the owner asset folder.
