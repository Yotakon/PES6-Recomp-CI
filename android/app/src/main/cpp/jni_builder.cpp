// Puente JNI del generador AOT (psp_recomp --auto) para la app Android.
//
// Reutiliza el CLI del framework PSPRecomp renombrando su main() a
// psprecomp_codegen_main() en CMake, de modo que la app ejecuta exactamente la
// misma generacion que el binario de escritorio. La salida de std::cout y
// std::cerr se captura y se devuelve a Kotlin como texto.

#include <jni.h>

#include <exception>
#include <mutex>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

extern int psprecomp_codegen_main(int argc, char **argv);

namespace {

std::mutex g_log_mutex;
std::string g_log;

class TeeBuf : public std::streambuf {
protected:
    std::streamsize xsputn(const char *data, std::streamsize size) override {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (g_log.size() < 512u * 1024u) g_log.append(data, static_cast<std::size_t>(size));
        return size;
    }
    int overflow(int ch) override {
        if (ch != EOF) {
            std::lock_guard<std::mutex> lock(g_log_mutex);
            if (g_log.size() < 512u * 1024u) g_log.push_back(static_cast<char>(ch));
        }
        return ch;
    }
};

std::string run_codegen(std::vector<std::string> args, bool &ok) {
    std::ostringstream captured;
    TeeBuf tee;
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        g_log.clear();
    }
    std::streambuf *old_out = std::cout.rdbuf(&tee);
    std::streambuf *old_err = std::cerr.rdbuf(&tee);

    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (auto &arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);

    int rc = 1;
    try {
        rc = psprecomp_codegen_main(static_cast<int>(args.size()), argv.data());
    } catch (const std::exception &e) {
        std::cout << "error: " << e.what() << '\n';
    } catch (...) {
        std::cout << "error desconocido en el generador\n";
    }

    std::cout.flush();
    std::cerr.flush();
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    ok = rc == 0;
    std::lock_guard<std::mutex> lock(g_log_mutex);
    return g_log;
}

std::string to_string(JNIEnv *env, jstring value) {
    if (value == nullptr) return {};
    const char *chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_com_yotakon_pes6recomp_NativeBuilder_pollLog(JNIEnv *env, jclass) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    return env->NewStringUTF(g_log.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_yotakon_pes6recomp_NativeBuilder_generateAuto(
        JNIEnv *env, jclass, jstring elf_path, jstring output_dir, jint unit_span,
        jstring seeds_path) {
    const std::string elf = to_string(env, elf_path);
    const std::string out = to_string(env, output_dir);
    const std::string seeds = to_string(env, seeds_path);
    std::ostringstream span;
    span << "0x" << std::hex << static_cast<unsigned>(unit_span);

    std::vector<std::string> args{"psp_recomp", elf, "--auto", out, "0x08804000", span.str()};
    if (!seeds.empty()) args.push_back(seeds);
    bool ok = false;
    std::string log = run_codegen(std::move(args), ok);
    if (!ok && log.empty()) log = "el generador termino con error sin mensaje";
    return env->NewStringUTF(log.c_str());
}
