"""The fonts of the GP-150's screen into src/ui/gp150/fonts, then commit them: waveOD's tools/mkfonts.py (WAVEOD_DIR)
with the sizes of this screen's approved drawings (320 x 240). Needs Node.js.

    python tools/gp150/fonts.py [font_name ...]
"""
import os
import sys

import paths

sys.path.insert(0, os.path.join(paths.WAVEOD, 'tools'))
from mkfonts import HERO, TEXT, main  # noqa: E402

FONTS = [
    ('gp_tag_10', 'SemiBold', 10, TEXT),
    ('gp_label_11', 'Bold', 11, TEXT),
    ('gp_body_13', 'Medium', 13, TEXT),
    ('gp_bold_13', 'Bold', 13, TEXT),
    ('gp_text_15', 'SemiBold', 15, TEXT),
    ('gp_bold_16', 'Bold', 16, TEXT),
    ('gp_value_20', 'Bold', 20, TEXT),
    ('gp_value_25', 'Bold', 25, TEXT),
    ('gp_title_27', 'Bold', 27, TEXT),
    ('gp_hero_58', 'Bold', 58, HERO),
]

if __name__ == '__main__':
    main(FONTS, os.path.join(paths.REPO, 'src', 'ui', 'gp150', 'fonts'))
