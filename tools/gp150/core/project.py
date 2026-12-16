"""One original GP-150 firmware image opened: container, application, menu windows and effect library."""
from . import htfw
from .app import App
from .library import Library

LIB_SECTION = 'd'
APP_SECTION = 'b'


class GP150:
    def __init__(self, blob):
        self.fw = htfw.Firmware(blob)
        if self.fw.model != 'GP-150':
            raise ValueError('this is a %s image; the tools open the GP-150' % self.fw.model)
        self.model = self.fw.model
        self.app = App(self.fw.data(APP_SECTION), flash_base=self.fw.section(APP_SECTION).flash)
        self.library = Library(self.fw.data(LIB_SECTION))
        self.windows_at, self.windows = self.app.find_windows(self.library)
        self.flash_room = self.fw.flash_limit(LIB_SECTION)

    @classmethod
    def open(cls, path):
        with open(path, 'rb') as f:
            return cls(f.read())

    def window(self, menu):
        return self.windows[menu]
