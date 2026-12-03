# dmgbuild settings for Undercut's disk image: the app on the left, an arrow, and Applications on the right.
# build-mac.sh passes the signed app's path as -D app=<path>.
import os.path

app = defines["app"]  # noqa: F821 (provided by dmgbuild)

format = "UDZO"
filesystem = "HFS+"
files = [app]
symlinks = {"Applications": "/Applications"}
icon = os.path.join(app, "Contents", "Resources", "Icon.icns")

background = "builtin-arrow"
window_rect = ((200, 140), (600, 360))
default_view = "icon-view"
show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False
icon_size = 128
text_size = 14
icon_locations = {"Undercut.app": (150, 170), "Applications": (450, 170)}
hide_extensions = ["Undercut.app"]
