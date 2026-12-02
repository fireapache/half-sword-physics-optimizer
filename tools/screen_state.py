"""Recognise game screens with colour heuristics on a 320x180 thumbnail (no stored game imagery).

python screen_state.py          -> prints the detected state and the raw scores
States: splash, main_menu, fight_setup, pause, results, death, other
"""
import sys

import numpy as np
from PIL import ImageGrab


def thumb():
	return np.asarray(ImageGrab.grab().resize((320, 180)).convert("RGB")).astype(np.int32)


def frac(px, cond):
	return float(cond(px[..., 0], px[..., 1], px[..., 2]).mean())


def is_red(r, g, b):
	return (r > 120) & (g < 40) & (b < 40)


def is_parchment(r, g, b):
	return (r > 170) & (g > 140) & (b > 100) & (r - b > 25) & (r - b < 110)


def scores(img=None):
	img = thumb() if img is None else img
	# boxes in 320x180 thumbnail coordinates (1280x720 / 4)
	return {
		"splash_red": frac(img[38:62, 60:265], is_red),
		"splash_button": frac(img[140:160, 120:200], is_parchment),
		"menu_free": frac(img[45:65, 120:205], is_parchment),
		"menu_prog": frac(img[18:38, 100:220], is_parchment),
		"setup_parch": frac(img[30:150, 190:290], is_parchment),
		"pause_parch": frac(img[25:140, 115:205], is_parchment),
		"results_btns": frac(img[55:125, 130:190], is_parchment),
		"dark": float((img.sum(axis=2) < 60).mean()),
		"death_red": frac(img[132:162, 125:195], is_red),
	}


def state(s=None):
	s = scores() if s is None else s
	if s["death_red"] > 0.03 and s["dark"] > 0.6:
		return "death"
	if s["splash_red"] > 0.12 and s["splash_button"] > 0.2:
		return "splash"
	if s["menu_free"] > 0.3 and s["menu_prog"] > 0.3 and s["dark"] > 0.5:
		return "main_menu"
	if s["setup_parch"] > 0.45:
		return "fight_setup"
	if s["pause_parch"] > 0.6:
		return "pause"
	if s["results_btns"] > 0.3:
		return "results"
	return "other"


if __name__ == "__main__":
	s = scores()
	print(state(s), {k: round(v, 3) for k, v in s.items()})
