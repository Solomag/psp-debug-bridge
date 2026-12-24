"""Screen recording: the frames of `pspdb video` (and F9 in `pspdb view`) into a
video file through ffmpeg. Frames arrive when the link manages to bring them;
the file runs at a steady rate, so each one is repeated until the next arrives
and the video keeps real time."""
import shutil
import subprocess
import sys
from pathlib import Path

FPS = 30
OUT_W, OUT_H = 480, 272


class VideoError(Exception):
    pass


def ffmpeg_args(exe: str, path: Path, w: int, h: int) -> list[str]:
    args = [exe, "-hide_banner", "-loglevel", "error", "-y",
            "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-r", str(FPS), "-i", "-"]
    if w != OUT_W:
        args += ["-vf", f"scale={OUT_W}:{OUT_H}:flags=neighbor"]
    if path.suffix.lower() in (".mp4", ".mkv", ".mov"):
        args += ["-c:v", "libx264", "-preset", "veryfast", "-crf", "18", "-pix_fmt", "yuv420p"]
    return args + [str(path)]


class Video:
    def __init__(self, path: Path, w: int, h: int):
        exe = shutil.which("ffmpeg")
        if not exe:
            raise VideoError("recording needs ffmpeg in PATH (https://ffmpeg.org; Windows: winget install ffmpeg)")
        path.parent.mkdir(parents=True, exist_ok=True)
        self.path, self.size = path, w * h * 3
        self.start: float | None = None
        self.written = 0
        self.last = b""
        # its own process group: Ctrl+C must reach pspdb only, which then ends the file properly
        own = ({"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if sys.platform == "win32"
               else {"start_new_session": True})
        self.proc = subprocess.Popen(ffmpeg_args(exe, path, w, h), stdin=subprocess.PIPE, **own)

    def _fill(self, upto: int) -> None:
        """repeat the last frame until the file holds `upto` frames"""
        try:
            while self.written < upto:
                self.proc.stdin.write(self.last)
                self.written += 1
        except (BrokenPipeError, OSError):
            raise VideoError(f"ffmpeg stopped while writing {self.path} (see its message above)")

    def add(self, rgb: bytes, t: float) -> None:
        """a frame taken at t (seconds, any steady clock)"""
        if len(rgb) != self.size:
            raise VideoError("the frame size changed during the recording")
        if self.start is None:
            self.start = t
        else:
            self._fill(round((t - self.start) * FPS))
        self.last = rgb

    def close(self, t: float) -> None:
        """end the file at time t"""
        try:
            if self.start is not None:
                self._fill(max(round((t - self.start) * FPS), self.written + 1))
        finally:
            try:
                self.proc.stdin.close()
            except OSError:
                pass
            try:
                code = self.proc.wait(timeout=60)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                raise VideoError(f"ffmpeg did not finish {self.path}")
            if code:
                raise VideoError(f"ffmpeg failed ({code}) on {self.path}")

    @property
    def seconds(self) -> float:
        return self.written / FPS
