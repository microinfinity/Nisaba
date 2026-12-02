#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# Nisaba Multi-ISA (glibc-hwcaps) Debian Packaging Script
# ------------------------------------------------------------------------------
# Builds three release variants of Nisaba (x86-64, x86-64-v3, x86-64-v4)
# without -march=native and packages them into a single all-in-one .deb
# (runtime libraries + glibc-hwcaps + static archives + headers + pkg-config).
# ==============================================================================

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

PKG_NAME="libnisaba"
PKG_VERSION=""
PKG_REVISION="1"
MAINTAINER="VAXP-OS Team <maintainers@vaxp.org>"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
BUILD_ROOT="${REPO_ROOT}/build-hwcaps"
OUTPUT_DIR="${REPO_ROOT}/dist"
JOBS="$(nproc 2>/dev/null || echo 4)"
CLEAN_BUILD=0
DO_STRIP=1
DO_VERIFY=1

usage() {
  cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --pkg-name <name>       Debian package name (default: ${PKG_NAME})
  --version <ver>         Package upstream version (default: parsed from meson.build)
  --revision <rev>        Debian package revision (default: ${PKG_REVISION})
  --build-root <dir>      Directory for build-v1/v3/v4 and staging (default: ${BUILD_ROOT})
  --output-dir <dir>      Output directory for the .deb package (default: ${OUTPUT_DIR})
  --jobs <N>              Parallel Ninja jobs (default: ${JOBS})
  --clean                 Remove existing build-v1/v3/v4 before building
  --no-strip              Keep unstripped symbols in libraries
  --skip-verify           Skip objdump ISA verification
  -h, --help              Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --pkg-name)    PKG_NAME="$2"; shift 2 ;;
    --version)     PKG_VERSION="$2"; shift 2 ;;
    --revision)    PKG_REVISION="$2"; shift 2 ;;
    --build-root)  BUILD_ROOT="$2"; shift 2 ;;
    --output-dir)  OUTPUT_DIR="$2"; shift 2 ;;
    --jobs)        JOBS="$2"; shift 2 ;;
    --clean)       CLEAN_BUILD=1; shift ;;
    --no-strip)    DO_STRIP=0; shift ;;
    --skip-verify) DO_VERIFY=0; shift ;;
    -h|--help)     usage; exit 0 ;;
    *)
      echo "Error: Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

# Sanity checks
for cmd in meson ninja dpkg-deb; do
  if ! command -v "${cmd}" >/dev/null 2>&1; then
    echo "Error: Required command '${cmd}' not found in PATH." >&2
    exit 1
  fi
done

if [[ "${ARCH}" != "amd64" ]]; then
  echo "Error: This glibc-hwcaps packaging script targets x86_64/amd64 (detected: ${ARCH})." >&2
  exit 1
fi

# Extract project version from meson.build if not specified
if [[ -z "${PKG_VERSION}" ]]; then
  PKG_VERSION="$(sed -n "s/^[[:space:]]*version[[:space:]]*:[[:space:]]*'\([^']*\)'.*/\1/p" "${REPO_ROOT}/meson.build" | head -n 1)"
  if [[ -z "${PKG_VERSION}" ]]; then
    echo "Error: Could not parse project version from ${REPO_ROOT}/meson.build." >&2
    exit 1
  fi
fi

FULL_VERSION="${PKG_VERSION}-${PKG_REVISION}"
STAGE_DIR="${BUILD_ROOT}/stage-${PKG_NAME}"
LIBDIR_REL="lib/x86_64-linux-gnu"
OUT_DEB="${OUTPUT_DIR}/${PKG_NAME}_${FULL_VERSION}_${ARCH}.deb"

echo "============================================================"
echo " Nisaba glibc-hwcaps .deb Packager"
echo "------------------------------------------------------------"
echo " Package     : ${PKG_NAME} (${FULL_VERSION}, ${ARCH})"
echo " Source root : ${REPO_ROOT}"
echo " Build root  : ${BUILD_ROOT}"
echo " Output .deb : ${OUT_DEB}"
echo " Jobs        : ${JOBS}"
echo "============================================================"

mkdir -p "${BUILD_ROOT}" "${OUTPUT_DIR}"

build_variant() {
  local tag="$1"
  local march="$2"
  local default_lib="$3"
  local bdir="${BUILD_ROOT}/build-${tag}"

  echo ""
  echo ">>> [${tag}] Configuring and building with -march=${march} (default_library=${default_lib})..."

  if [[ "${CLEAN_BUILD}" -eq 1 && -d "${bdir}" ]]; then
    rm -rf "${bdir}"
  fi

  local setup_args=(
    --prefix=/usr
    --libdir="${LIBDIR_REL}"
    --buildtype=release
    -Dnative_arch=false
    -Ddefault_library="${default_lib}"
    -Dbuild_tests=false
    -Dbuild_examples=false
    -Dbuild_benchmarks=false
    -Dc_args="-march=${march}"
    -Dcpp_args="-march=${march}"
  )

  if [[ -f "${bdir}/build.ninja" ]]; then
    meson setup --reconfigure "${bdir}" "${REPO_ROOT}" "${setup_args[@]}"
  else
    meson setup "${bdir}" "${REPO_ROOT}" "${setup_args[@]}"
  fi

  ninja -C "${bdir}" -j "${JOBS}"
}

# 1. Build all three ISA levels
build_variant "v1" "x86-64"    "both"
build_variant "v3" "x86-64-v3" "shared"
build_variant "v4" "x86-64-v4" "shared"

# 2. Stage package root from baseline (v1) install
echo ""
echo ">>> Staging package files into ${STAGE_DIR}..."
rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}"

DESTDIR="${STAGE_DIR}" meson install -C "${BUILD_ROOT}/build-v1" --no-rebuild

# 3. Install glibc-hwcaps optimized shared libraries (v3 & v4)
HWCAPS_BASE="${STAGE_DIR}/usr/${LIBDIR_REL}/glibc-hwcaps"
install -Dm755 "${BUILD_ROOT}/build-v3/libnisaba.so" \
  "${HWCAPS_BASE}/x86-64-v3/libnisaba.so"
install -Dm755 "${BUILD_ROOT}/build-v4/libnisaba.so" \
  "${HWCAPS_BASE}/x86-64-v4/libnisaba.so"

if [[ -f "${BUILD_ROOT}/build-v3/backend_os/libnisaba_backend_os.so" ]]; then
  install -Dm755 "${BUILD_ROOT}/build-v3/backend_os/libnisaba_backend_os.so" \
    "${HWCAPS_BASE}/x86-64-v3/libnisaba_backend_os.so"
fi

if [[ -f "${BUILD_ROOT}/build-v4/backend_os/libnisaba_backend_os.so" ]]; then
  install -Dm755 "${BUILD_ROOT}/build-v4/backend_os/libnisaba_backend_os.so" \
    "${HWCAPS_BASE}/x86-64-v4/libnisaba_backend_os.so"
fi

# 4. Strip binaries if requested
if [[ "${DO_STRIP}" -eq 1 ]] && command -v strip >/dev/null 2>&1; then
  echo ""
  echo ">>> Stripping libraries..."
  find "${STAGE_DIR}/usr/${LIBDIR_REL}" -type f -name '*.so*' -exec strip --strip-unneeded {} +
  find "${STAGE_DIR}/usr/${LIBDIR_REL}" -type f -name '*.a'   -exec strip --strip-debug {} +
fi

# 5. ISA verification via objdump
if [[ "${DO_VERIFY}" -eq 1 ]] && command -v objdump >/dev/null 2>&1; then
  echo ""
  echo ">>> Verifying ISA instructions across variants..."

  count_regs() {
    local bin="$1"
    local pattern="$2"
    local c
    c="$(objdump -d --no-show-raw-insn "${bin}" | grep -Ec "${pattern}" || true)"
    echo "${c}"
  }

  for lib_rel in \
    "usr/${LIBDIR_REL}/libnisaba.so" \
    "usr/${LIBDIR_REL}/libnisaba_backend_os.so"; do
    bin="${STAGE_DIR}/${lib_rel}"
    [[ -f "${bin}" ]] || continue
    ymm_cnt="$(count_regs "${bin}" '%ymm[0-9]')"
    zmm_cnt="$(count_regs "${bin}" '%zmm[0-9]')"
    echo "  [v1 baseline] ${lib_rel}: ymm=${ymm_cnt}, zmm=${zmm_cnt}"
    if [[ "${ymm_cnt}" -gt 0 || "${zmm_cnt}" -gt 0 ]]; then
      echo "Error: Baseline x86-64 library '${lib_rel}' contains AVX/AVX-512 instructions! Aborting." >&2
      exit 1
    fi
  done

  for lib_name in libnisaba.so libnisaba_backend_os.so; do
    v3_bin="${HWCAPS_BASE}/x86-64-v3/${lib_name}"
    if [[ -f "${v3_bin}" ]]; then
      ymm_cnt="$(count_regs "${v3_bin}" '%ymm[0-9]')"
      zmm_cnt="$(count_regs "${v3_bin}" '%zmm[0-9]')"
      echo "  [v3 AVX2    ] glibc-hwcaps/x86-64-v3/${lib_name}: ymm=${ymm_cnt}, zmm=${zmm_cnt}"
      if [[ "${zmm_cnt}" -gt 0 ]]; then
        echo "Error: x86-64-v3 library '${lib_name}' contains AVX-512 (%zmm) instructions! Aborting." >&2
        exit 1
      fi
    fi

    v4_bin="${HWCAPS_BASE}/x86-64-v4/${lib_name}"
    if [[ -f "${v4_bin}" ]]; then
      ymm_cnt="$(count_regs "${v4_bin}" '%ymm[0-9]')"
      zmm_cnt="$(count_regs "${v4_bin}" '%zmm[0-9]')"
      echo "  [v4 AVX-512 ] glibc-hwcaps/x86-64-v4/${lib_name}: ymm=${ymm_cnt}, zmm=${zmm_cnt}"
    fi
  done
fi

# 6. Compute Debian runtime dependencies via dpkg-shlibdeps
DEPENDS_LINE=""
if command -v dpkg-shlibdeps >/dev/null 2>&1; then
  echo ""
  echo ">>> Computing shared library dependencies via dpkg-shlibdeps..."
  SHLIBS_TMP="$(mktemp -d)"
  trap 'rm -rf "${SHLIBS_TMP}"' EXIT
  mkdir -p "${SHLIBS_TMP}/debian"
  cat > "${SHLIBS_TMP}/debian/control" <<EOF
Source: ${PKG_NAME}

Package: ${PKG_NAME}
Architecture: ${ARCH}
EOF
  SHLIB_TARGETS=()
  for f in \
    "${STAGE_DIR}/usr/${LIBDIR_REL}/libnisaba.so" \
    "${STAGE_DIR}/usr/${LIBDIR_REL}/libnisaba_backend_os.so"; do
    [[ -f "${f}" ]] && SHLIB_TARGETS+=("${f}")
  done

  if [[ "${#SHLIB_TARGETS[@]}" -gt 0 ]]; then
    RAW_DEPS="$( (cd "${SHLIBS_TMP}" && dpkg-shlibdeps --ignore-missing-info -O "${SHLIB_TARGETS[@]}") 2>/dev/null || true )"
    DEPENDS_LINE="$(printf '%s\n' "${RAW_DEPS}" | sed -n 's/^shlibs:Depends=//p' | head -n 1)"
  fi
fi

# 7. Create DEBIAN metadata and maintainer scripts
mkdir -p "${STAGE_DIR}/DEBIAN"
INSTALLED_SIZE="$(du -sk "${STAGE_DIR}/usr" | awk '{print $1}')"

{
  echo "Package: ${PKG_NAME}"
  echo "Version: ${FULL_VERSION}"
  echo "Section: libs"
  echo "Priority: optional"
  echo "Architecture: ${ARCH}"
  echo "Maintainer: ${MAINTAINER}"
  echo "Installed-Size: ${INSTALLED_SIZE}"
  if [[ -n "${DEPENDS_LINE}" ]]; then
    echo "Depends: ${DEPENDS_LINE}"
  fi
  echo "Provides: nisaba, libnisaba-dev"
  echo "Description: Nisaba full-stack graphics engine with glibc-hwcaps multi-ISA libraries"
  echo " All-in-one package containing baseline x86-64 libraries, glibc-hwcaps"
  echo " optimized shared libraries (x86-64-v3 AVX2+FMA and x86-64-v4 AVX-512),"
  echo " static archives, C++ headers, and pkg-config metadata for VAXP-OS."
} > "${STAGE_DIR}/DEBIAN/control"

cat > "${STAGE_DIR}/DEBIAN/triggers" <<'EOF'
activate-noawait ldconfig
EOF

cat > "${STAGE_DIR}/DEBIAN/shlibs" <<EOF
libnisaba 0 ${PKG_NAME} (>= ${PKG_VERSION})
libnisaba_backend_os 0 ${PKG_NAME} (>= ${PKG_VERSION})
EOF

cat > "${STAGE_DIR}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
  ldconfig
fi
exit 0
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"

cat > "${STAGE_DIR}/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "remove" ] || [ "$1" = "purge" ]; then
  ldconfig
fi
exit 0
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/postrm"

# 8. Build the .deb package
echo ""
echo ">>> Building ${OUT_DEB}..."
dpkg-deb --root-owner-group --build "${STAGE_DIR}" "${OUT_DEB}"

echo ""
echo "============================================================"
echo " Done! Package created:"
echo "   ${OUT_DEB}"
echo " Size: $(du -h "${OUT_DEB}" | awk '{print $1}')"
echo "============================================================"

