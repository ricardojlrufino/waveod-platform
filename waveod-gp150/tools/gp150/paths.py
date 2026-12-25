"""Where the tools find the files that are not in git (.local/gp150 of waveod-gp150): the manufacturer's firmware,
the reference capture, presets and traces. Each path can be changed by the environment variable named here."""
import os

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def _env(name, *default):
    return os.environ.get(name) or os.path.join(*default)


WAVEOD = _env('WAVEOD_DIR', REPO, '..', 'waveod')                          # waveOD's tree (studio/, src/)


LOCAL = _env('GP150_LOCAL', REPO, '.local', 'gp150')
FIRMWARE_DIR = os.path.join(LOCAL, 'firmware')
OFFICIAL = _env('GP150_FIRMWARE', FIRMWARE_DIR, 'GP-150 Firmware V1.1.1.bin')   # the manufacturer's V1.1.1 update
BASE = _env('GP150_BASE', FIRMWARE_DIR, 'GP-150_V1.1.1_base.bin')              # pack_waveod's base and the image to go back to
FLASH_CAPTURE = _env('GP150_FLASH_CAPTURE', FIRMWARE_DIR, 'firmware-update.pcapng')   # a USB capture of a Suite update
FLASH_REF_BIN = _env('GP150_FLASH_REF_BIN', FIRMWARE_DIR, 'firmware-update-image.bin')  # the image sent in it
PRESETS = _env('GP150_BACKUP', LOCAL, 'presets')                               # .prst files of the original, for the checks
TRACES = os.path.join(LOCAL, 'work')
ON_PEDAL = os.path.join(TRACES, 'on-pedal.bin')                               # the last image flash_pedal.py wrote
