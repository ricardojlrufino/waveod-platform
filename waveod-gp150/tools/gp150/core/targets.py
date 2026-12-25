"""The addresses of the original GP-150 application that the emulator (uiemu.py) hooks and calls, for V1.1.1."""
from dataclasses import dataclass


@dataclass(frozen=True)
class Target:
    version: str                  # HTFW version of the image these addresses belong to
    app_version: str              # the label inside section b
    rt_entry: int
    lcd_send: int
    ticks: int                    # RAM: SysTick overflow counter
    screen: int                   # RAM: current screen id
    flash_read: int
    flash_erase: int
    flash_program: int
    boot_check: int
    audio_wait: int
    key_scan: int
    ui_post: int
    lv_flush_wait: int
    lv_tick: int                  # RAM: LVGL tick state, the milliseconds at +4


GP150 = Target(version='V1.1.1', app_version='V111', rt_entry=0x460, lcd_send=0x2fe40, ticks=0x202584e0,
               screen=0x202584f4, flash_read=0x10b5c, flash_erase=0x10978, flash_program=0x10a98, boot_check=0x20e38,
               audio_wait=0x5d28, key_scan=0x151d4, ui_post=0x2a760, lv_flush_wait=0x80030584, lv_tick=0x20258fe4)


def for_project(project):
    """the table of an opened image; refuses a model, firmware version or app label it was not made for"""
    t = GP150
    if (project.model, project.fw.version, project.app.version) != ('GP-150', t.version, t.app_version):
        raise ValueError('core/targets.py maps the app of the GP-150 %s only, not this %s %s' % (
            t.version, project.model, project.fw.version))
    return t
