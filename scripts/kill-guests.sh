#!/system/bin/sh
# Kills every guest process: they show the guest program's name, so match the binary
# (through any thread: an exited main thread has no exe link).
for p in /proc/[0-9]*; do
  for t in "$p"/task/*; do
    case "$(readlink "$t/exe" 2>/dev/null)" in
      */ikernel*) kill -9 "${p#/proc/}" 2>/dev/null; break ;;
    esac
  done
done
