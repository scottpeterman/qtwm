#!/usr/bin/python3
# Test client for qtwm: a GTK3 window with a client-side HeaderBar (sets _MOTIF_WM_HINTS
# decorations=0), driven by a timed script so the WM features can be checked headless.
import sys
import gi
gi.require_version("Gtk", "3.0")
from gi.repository import Gtk, GLib, Gdk

win = Gtk.Window()
hb = Gtk.HeaderBar(title="GTK CSD app", show_close_button=True)
win.set_titlebar(hb)
win.set_default_size(420, 260)
win.add(Gtk.Label(label="client-side decorations"))
win.connect("destroy", Gtk.main_quit)
win.show_all()

state = {"dialog": None, "notif": None}

def step(name):
    print("STEP", name, flush=True)
    if name == "dialog":
        d = Gtk.MessageDialog(transient_for=win, modal=True, message_type=Gtk.MessageType.INFO,
                              buttons=Gtk.ButtonsType.OK, text="Transient dialog")
        d.connect("response", lambda d, r: d.destroy())
        d.show_all()
        state["dialog"] = d
    elif name == "close-dialog":
        state["dialog"].destroy()
    elif name == "fullscreen":
        win.fullscreen()
    elif name == "unfullscreen":
        win.unfullscreen()
    elif name == "maximize":
        win.maximize()
    elif name == "unmaximize":
        win.unmaximize()
    elif name == "iconify":
        win.iconify()
    elif name == "deiconify":
        win.deiconify()
        win.present()
    elif name == "notification":
        n = Gtk.Window(type_hint=Gdk.WindowTypeHint.NOTIFICATION)
        n.add(Gtk.Label(label="  notification  "))
        n.move(600, 20)
        n.show_all()
        state["notif"] = n
    elif name == "quit":
        Gtk.main_quit()
    return False

t = 1500
for name in sys.argv[1:]:
    GLib.timeout_add(t, step, name)
    t += 1500

Gtk.main()
