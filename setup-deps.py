import os
import sys
import platform
import urllib.request
import zipfile
import shutil
import subprocess
import tempfile

PYROWAVE_REPOSITORY = "https://github.com/AlkaidLab/pyrowave.git"
PYROWAVE_REVISION = "cc91cbf6363721d19d135d05ca8e3d8665ea6afd"

ORGANIZATION = "moonlight-stream"
PREBUILT_REPO = "moonlight-qt-deps"
TAG = "v19"

def get_platform_config():
    system = platform.system()
    if system == "Darwin":
        return "mac", "macos-universal.zip"
    if system == "Linux":
        return "steamlink", "steamlink.zip"

    print(f"Error: Unsupported platform ({system})")
    sys.exit(1)

def download_and_extract():
    system = platform.system()
    subfolder, asset_name = get_platform_config()
    
    target_dir = os.path.join(os.getcwd(), "libs", subfolder)
    url = f"https://github.com/{ORGANIZATION}/{PREBUILT_REPO}/releases/download/{TAG}/{asset_name}"

    if os.path.exists(target_dir):
        print("Cleaning target directory...")
        shutil.rmtree(target_dir)

    os.makedirs(target_dir, exist_ok=True)

    archive_path = os.path.join(target_dir, asset_name)

    print(f"Downloading {asset_name}...")
    try:
        urllib.request.urlretrieve(url, archive_path)
    except Exception as e:
        print(f"Download failed: {e}")
        sys.exit(1)

    print(f"Extracting {asset_name}...")
    with zipfile.ZipFile(archive_path, 'r') as zip_ref:
        zip_ref.extractall(target_dir)

    os.remove(archive_path)
    print(f"Dependencies successfully deployed")

    if system == "Darwin":
        with tempfile.TemporaryDirectory(prefix="pyrowave-build-") as temp_dir:
            source_dir = os.path.join(temp_dir, "pyrowave")
            prefix = os.path.join(os.getcwd(), "libs", "mac")
            script_root = os.path.dirname(os.path.abspath(__file__))
            print(f"Building pinned PyroWave runtime {PYROWAVE_REVISION}...")
            subprocess.run(["git", "init", "--quiet", source_dir], check=True)
            git = ["git", "-C", source_dir]
            subprocess.run([*git, "remote", "add", "origin", PYROWAVE_REPOSITORY], check=True)
            subprocess.run([*git, "fetch", "--depth", "1", "--no-tags", "origin", PYROWAVE_REVISION], check=True)
            subprocess.run([*git, "checkout", "--detach", PYROWAVE_REVISION], check=True)
            subprocess.run(
                [*git, "submodule", "update", "--init", "--recursive", "--depth", "1", "--jobs", "4"],
                check=True,
            )
            build_env = os.environ.copy()
            build_env["PYROWAVE_BUILD_DIR"] = os.path.join(temp_dir, "pyrowave-build")
            build_env.setdefault("PYROWAVE_ARCH", build_env.get("MOONLIGHT_ARCH", platform.machine()))
            subprocess.run(
                [os.path.join(script_root, "scripts", "build-pyrowave-runtime.sh"), source_dir, prefix],
                check=True,
                env=build_env,
            )

if __name__ == "__main__":
    download_and_extract()
