#!/usr/bin/env python3
"""按 project.json 构建 NativeActivity 应用；Python 3.10+，无需 Gradle。"""
import argparse
import hashlib
import urllib.request
import json
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

ANDROID = Path(__file__).resolve().parent
ROOT = ANDROID.parent
BUILD = ANDROID / "build"
XML_ANDROID = "{http://schemas.android.com/apk/res/android}"


def fail(message):
    raise RuntimeError(message)


def version_key(path):
    return tuple(int(n) for n in re.findall(r"\d+", path.name))


def executable(directory, name):
    for suffix in ((".exe", ".bat", ".cmd", "") if os.name == "nt" else ("",)):
        candidate = directory / (name + suffix)
        if candidate.is_file():
            return candidate
    return None


def read_project():
    if not (ROOT / "src/aino.hpp").is_file():
        fail("缺少 src/aino.hpp")
    config = json.loads((ANDROID / "project.json").read_text(encoding="utf-8-sig"))
    if not isinstance(config, dict):
        fail("project.json 顶层必须是 JSON 对象")
    for key in ("name", "application_id", "version_name"):
        if not isinstance(config.get(key), str) or not config[key].strip():
            fail(f"project.json: {key} 必须是非空字符串")
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+", config["application_id"]):
        fail("application_id 应为点分包名，例如 com.example.myapp")
    code = config.get("version_code")
    if type(code) is not int or not 1 <= code <= 2100000000:
        fail("version_code 必须是 1..2100000000 的整数")
    sources = config.get("sources")
    if not isinstance(sources, list) or not sources:
        fail("sources 必须是非空的源码路径列表")
    for source in sources:
        if not isinstance(source, str) or Path(source).is_absolute():
            fail("sources 必须使用相对于项目根目录的路径")
        resolved = (ROOT / source).resolve()
        if not resolved.is_relative_to(ROOT) or not resolved.is_file() or ";" in source:
            fail(f"应用源码不存在或不在项目内：{source}")
    config.setdefault("apk_name", config["application_id"].split(".")[-1])
    if not isinstance(config["apk_name"], str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", config["apk_name"]):
        fail("apk_name 只能包含字母、数字、点、下划线和连字符")
    config.setdefault("min_sdk", 29)
    config.setdefault("target_sdk", 35)
    if (type(config["min_sdk"]) is not int or type(config["target_sdk"]) is not int
            or not 29 <= config["min_sdk"] <= config["target_sdk"]):
        fail("需要整数 SDK 版本，且 29 <= min_sdk <= target_sdk")
    return config


def detect_sdk():
    for key in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        if os.environ.get(key):
            path = Path(os.environ[key]).expanduser().resolve()
            if not path.is_dir():
                fail(f"{key} 指向不存在的目录：{path}")
            return path
    candidates = [Path.home() / "Android/Sdk", Path.home() / "Library/Android/sdk"]
    if os.environ.get("LOCALAPPDATA"):
        candidates.append(Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk")
    for path in candidates:
        if path.is_dir():
            return path.resolve()
    fail("找不到 Android SDK；安装 Android Studio 的 SDK，并设置 ANDROID_HOME")


def detect_java():
    if os.environ.get("JAVA_HOME"):
        candidates = [Path(os.environ["JAVA_HOME"])]
    else:
        compiler = shutil.which("javac")
        candidates = [Path(compiler).resolve().parent.parent] if compiler else []
        candidates += [Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "Android/Android Studio/jbr",
                       Path("/Applications/Android Studio.app/Contents/jbr/Contents/Home"),
                       Path("/opt/android-studio/jbr")]
    for path in candidates:
        if all(executable(path / "bin", tool) for tool in ("java", "javac", "keytool")):
            return path.resolve()
    fail("找不到完整 JDK；安装 JDK 17+ 或使用 Android Studio 的 jbr，并设置 JAVA_HOME")


def remove_build_path(path):
    # 拒绝通过 build 符号链接删除项目之外的数据。
    if not path.resolve().is_relative_to(ANDROID / "build"):
        fail(f"拒绝清理项目构建目录之外的路径：{path.resolve()}")
    if path.exists():
        shutil.rmtree(path)


class AndroidBuild:
    def __init__(self, config, abi):
        self.config = config
        self.abi = abi
        self.sdk = detect_sdk()
        self.java_home = detect_java()
        self.env = dict(os.environ, JAVA_HOME=str(self.java_home))
        java = executable(self.java_home / "bin", "java")
        version = subprocess.run([str(java), "-version"], capture_output=True, text=True, check=True)
        match = re.search(r'version "(\d+)', version.stderr + version.stdout)
        if not match or int(match[1]) < 17:
            fail("Android 构建需要 JDK 17 或更新版本；请调整 JAVA_HOME")
        if os.environ.get("ANDROID_NDK_HOME"):
            self.ndk = Path(os.environ["ANDROID_NDK_HOME"]).expanduser().resolve()
        else:
            candidates = sorted((self.sdk / "ndk").glob("*"), key=version_key, reverse=True)
            self.ndk = next((p for p in candidates if (p / "build/cmake/android.toolchain.cmake").is_file()), None)
        if self.ndk is None or not (self.ndk / "build/cmake/android.toolchain.cmake").is_file():
            fail("找不到 NDK；在 SDK Tools 中安装 NDK 26+，或设置 ANDROID_NDK_HOME")
        revision = re.search(r"Pkg.Revision\s*=\s*(\d+)", (self.ndk / "source.properties").read_text())
        if not revision or int(revision[1]) < 26:
            fail("需要 Android NDK 26 或更新版本")
        self.platform = self.sdk / "platforms" / f"android-{config['target_sdk']}" / "android.jar"
        if not self.platform.is_file():
            fail(f"缺少 SDK Platform：请安装 platforms;android-{config['target_sdk']}")
        self.cmake = self.cmake_tool("cmake")
        self.ninja = self.cmake_tool("ninja")
        self.tools = {name: self.sdk_tool(name) for name in ("aapt2", "d8", "zipalign", "apksigner")}
        self.output = BUILD / (config["apk_name"] + ".apk")

    def sdk_tool(self, name):
        for directory in sorted((self.sdk / "build-tools").glob("*"), key=version_key, reverse=True):
            path = executable(directory, name)
            if path:
                return path
        fail(f"找不到 {name}；在 SDK Tools 中安装 Android SDK Build-Tools")

    def cmake_tool(self, name):
        for version in sorted((self.sdk / "cmake").glob("*"), key=version_key, reverse=True):
            path = executable(version / "bin", name)
            if path:
                return path
        path = shutil.which(name)
        if path:
            return Path(path)
        fail(f"找不到 {name}；在 Android Studio 的 SDK Tools 中安装 CMake")

    def run(self, command):
        print("[aino] " + " ".join(str(c) for c in command), flush=True)
        subprocess.run([str(c) for c in command], check=True, env=self.env)

    def build_so(self):
        obj = BUILD / "obj" / self.abi
        command = [self.cmake, "-G", "Ninja", "-S", ANDROID, "-B", obj,
                   f"-DCMAKE_TOOLCHAIN_FILE={self.ndk}/build/cmake/android.toolchain.cmake",
                   f"-DANDROID_ABI={self.abi}", f"-DANDROID_PLATFORM=android-{self.config['min_sdk']}",
                   "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_MAKE_PROGRAM={self.ninja}"]
        for name in ("AINO_FREETYPE_DIR", "AINO_FREETYPE_URL", "AINO_LX_BUNDLE_FILE"):
            if os.environ.get(name):
                command.append(f"-D{name}={os.environ[name]}")
        self.run(command)
        self.run([self.cmake, "--build", obj, "--target", "main"])
        return obj / "libmain.so"

    def http_dependencies(self):
        # The transport uses OkHttp for WebDAV methods missing from HttpURLConnection.
        dependencies = {
            "com.squareup.okhttp3:okhttp:4.12.0": "b1050081b14bb7a3a7e55a4d3ef01b5dcfabc453b4573a4fc019767191d5f4e0",
            "com.squareup.okio:okio-jvm:3.9.0": "ddc386ff14bd25d5c934167196eaf45b18de4f28e1c55a4db37ae594cbfd37e4",
            "org.jetbrains.kotlin:kotlin-stdlib:1.9.24": "858b902696da9cf585ab9d98ffc1c2712269828354dfe9107e3711b084a36468",
        }
        cache = BUILD / "deps"
        cache.mkdir(exist_ok=True)
        for spec, digest in dependencies.items():
            group, artifact, version = spec.split(":")
            path = cache / f"{artifact}-{version}.jar"
            if not path.is_file():
                url = f"https://repo.maven.apache.org/maven2/{group.replace('.', '/')}/{artifact}/{version}/{path.name}"
                with urllib.request.urlopen(url, timeout=60) as response:
                    data = response.read()
                if hashlib.sha256(data).hexdigest() != digest:
                    fail(f"依赖校验失败：{spec}")
                path.write_bytes(data)
            if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                fail(f"依赖校验失败：{path}")
            yield path

    def build_dex(self):
        sources = sorted((ANDROID / "app/java").rglob("*.java"))
        if not sources:
            return None
        deps = list(self.http_dependencies())
        classes = BUILD / "classes"
        remove_build_path(classes)
        classes.mkdir()
        self.run([executable(self.java_home / "bin", "javac"), "--release", "8", "-encoding", "UTF-8",
                  "-classpath", os.pathsep.join(map(str, [self.platform, *deps])), "-d", classes, *sources])
        dex = BUILD / "classes.dex"
        dex.unlink(missing_ok=True)
        self.run([self.tools["d8"], "--release", "--min-api", self.config["min_sdk"],
                  "--lib", self.platform, "--output", BUILD, *deps, *sorted(classes.rglob("*.class"))])
        return dex

    def manifest(self):
        content = (ANDROID / "app/AndroidManifest.xml").read_text(encoding="utf-8")
        values = {"AINO_APP_NAME": self.config["name"], "AINO_APPLICATION_ID": self.config["application_id"],
                  "AINO_VERSION_NAME": self.config["version_name"], "AINO_VERSION_CODE": self.config["version_code"],
                  "AINO_MIN_SDK": self.config["min_sdk"], "AINO_TARGET_SDK": self.config["target_sdk"]}
        for name, value in values.items():
            content = content.replace("@" + name + "@", escape(str(value), {'"': "&quot;"}))
        if re.search(r"@AINO_\w+@", content):
            fail("Manifest 含未知的 AINO 占位符")
        path = BUILD / "AndroidManifest.xml"
        path.write_text(content, encoding="utf-8")
        activity = ET.fromstring(content).find("application/activity")
        self.component = self.config["application_id"] + "/" + activity.attrib[XML_ANDROID + "name"]
        return path

    def package(self, so, dex):
        compiled = BUILD / "res.flata"
        self.run([self.tools["aapt2"], "compile", "--dir", ANDROID / "app/res", "-o", compiled])
        self.run([self.tools["aapt2"], "link", "-o", BUILD / "base.apk", "-I", self.platform,
                  "--manifest", self.manifest(), "--auto-add-overlay", compiled])
        staged = BUILD / "staged.apk"
        with zipfile.ZipFile(BUILD / "base.apk") as src, zipfile.ZipFile(staged, "w", zipfile.ZIP_DEFLATED) as dst:
            for item in src.infolist():
                dst.writestr(item, src.read(item.filename))
            dst.writestr(f"lib/{self.abi}/libmain.so", so.read_bytes())
            # OkHttp uses the public suffix list for cookie scope.
            with zipfile.ZipFile(BUILD / "deps/okhttp-4.12.0.jar") as http:
                resource = "okhttp3/internal/publicsuffix/publicsuffixes.gz"
                dst.writestr(resource, http.read(resource))
            if dex:
                dst.writestr("classes.dex", dex.read_bytes())
        aligned = BUILD / "aligned.apk"
        self.run([self.tools["zipalign"], "-f", "4", staged, aligned])
        keystore = Path.home() / ".android/debug.keystore"
        if not keystore.exists():
            keystore.parent.mkdir(parents=True, exist_ok=True)
            self.run([executable(self.java_home / "bin", "keytool"), "-genkeypair", "-keystore", keystore,
                      "-alias", "androiddebugkey", "-storepass", "android", "-keypass", "android",
                      "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
                      "-dname", "CN=Android Debug,O=Android,C=US"])
        self.run([self.tools["apksigner"], "sign", "--ks", keystore, "--ks-pass", "pass:android",
                  "--key-pass", "pass:android", "--out", self.output, aligned])
        self.run([self.tools["apksigner"], "verify", self.output])
        print(f"[aino] APK: {self.output}", flush=True)

    def install(self, launch):
        adb = executable(self.sdk / "platform-tools", "adb")
        if not adb:
            fail("安装到设备需要 Android SDK Platform-Tools（adb）")
        self.run([adb, "install", "-r", self.output])
        if launch:
            self.run([adb, "shell", "am", "start", "-n", self.component])


def main():
    parser = argparse.ArgumentParser(description="构建 project.json 配置的 aino Android 应用（Python 3.10+）")
    parser.add_argument("--install", action="store_true", help="构建后安装到设备")
    parser.add_argument("--launch", action="store_true", help="构建、安装并启动")
    parser.add_argument("--clean", action="store_true", help="先清理本项目的构建目录")
    parser.add_argument("--doctor", action="store_true", help="检查项目和工具链，不编译或下载依赖")
    parser.add_argument("--abi", choices=("arm64-v8a", "armeabi-v7a", "x86_64"), default="arm64-v8a", help="设备 ABI，默认 arm64-v8a")
    args = parser.parse_args()
    build = AndroidBuild(read_project(), args.abi)
    if args.doctor:
        for name, path in {"SDK": build.sdk, "NDK": build.ndk, "JDK": build.java_home,
                           "CMake": build.cmake, "Ninja": build.ninja, **build.tools}.items():
            print(f"{name}: {path}")
        print("项目与工具链检查通过；可以执行构建。")
        return
    if args.clean:
        remove_build_path(BUILD)
    BUILD.mkdir(exist_ok=True)
    build.package(build.build_so(), build.build_dex())
    if args.install or args.launch:
        build.install(args.launch)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, ValueError, KeyError, ET.ParseError, subprocess.CalledProcessError) as error:
        sys.exit(f"[aino] {error}")
