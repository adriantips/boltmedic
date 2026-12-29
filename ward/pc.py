"""Real PCs. Prints which programs they run, so the ward and the PC can tell they mean the same ones."""
import glob, hashlib, os

HERE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "pc", "patients")


def build():
    h = hashlib.sha256()
    for f in sorted(glob.glob(f"{HERE}/*.elf")):
        with open(f, "rb") as b:
            h.update(hashlib.sha256(b.read()).digest())
    return h.hexdigest()[:12]


if __name__ == "__main__":
    print(build())
