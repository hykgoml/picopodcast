# /// script
# dependencies = ["pillow"]
# ///
"""Try the player's screens: uv run simulator/__main__.py

Keys: A, B, X and Y, or Return for A, Escape for B, and the up and down arrows for X and Y.
Plus and minus are the volume buttons.
"""

import time
import tkinter as tk

from PIL import Image, ImageTk
from screens import STEP, H, Player, W

ZOOM = 2
KEYS = {"a": "A", "b": "B", "x": "X", "y": "Y", "Return": "A", "Escape": "B", "Up": "X", "Down": "Y",
        "plus": "+", "equal": "+", "minus": "-"}


class Window:
    def __init__(self):
        self.player = Player()
        self.player.lib.fake_splash(1000)
        self.root = tk.Tk()
        self.root.title("PicoPodcast")
        self.root.configure(bg="#1d2420")
        self.releases = {}
        self.view = tk.Label(self.root, bd=0)
        self.view.grid(row=0, column=1, rowspan=2, pady=14)
        for key, row, column in (("A", 0, 0), ("B", 1, 0), ("X", 0, 2), ("Y", 1, 2), ("+", 0, 3), ("-", 1, 3)):
            button = tk.Label(self.root, text=key, width=3, height=2, bg="#e9e9e4", fg="#222", font=("Helvetica", 16))
            button.grid(row=row, column=column, padx=10, pady=20, sticky="n" if row == 0 else "s")
            button.bind("<ButtonPress-1>", lambda _, k=key: self.player.key(k, True))
            button.bind("<ButtonRelease-1>", lambda _, k=key: self.player.key(k, False))
        self.root.bind("<KeyPress>", self.down)
        self.root.bind("<KeyRelease>", self.up)
        self.last = time.monotonic()
        self.show()
        self.tick()

    def down(self, event):
        if key := KEYS.get(event.keysym):
            if key in self.releases:  # the Mac repeats held keys; ignore that
                self.root.after_cancel(self.releases.pop(key))
            else:
                self.player.key(key, True)

    def up(self, event):
        if key := KEYS.get(event.keysym):
            self.releases[key] = self.root.after(30, self.release, key)

    def release(self, key):
        self.releases.pop(key, None)
        self.player.key(key, False)

    def show(self):
        image = self.player.image() if self.player.awake else Image.new("RGB", (W, H))
        self.photo = ImageTk.PhotoImage(image.resize((W * ZOOM, H * ZOOM), Image.NEAREST))
        self.view.configure(image=self.photo)

    def tick(self):
        elapsed = int((time.monotonic() - self.last) * 1000) // STEP * STEP
        if elapsed:
            self.last += elapsed / 1000
            before, awake = self.player.draws, self.player.awake
            self.player.wait(min(elapsed, 1000))
            if self.player.draws != before or self.player.awake != awake:
                self.show()
        self.root.after(15, self.tick)


if __name__ == "__main__":
    Window().root.mainloop()
