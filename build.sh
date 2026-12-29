#!/bin/bash

function _help(){
	echo "Usage: build.sh --device munch"
	echo
	echo "Build EDK2 for POCO F4 / Redmi K40S (munch)."
	echo
	echo "Options: "
	echo "	--device munch, -d munch: build for munch."
	echo "	--chinese, -c:           use hub.nuaa.cf for submodule cloning."
	echo "	--release MODE, -r MODE: Release mode for building, default is 'RELEASE', 'DEBUG' alternatively."
	echo "	--toolchain TOOLCHAIN:   Set toolchain, default is 'CLANG38'."
	echo "	--uart, -u:              compile with UART support, print debug messages to uart debug port."
	echo " 	--skip-rootfs-gen:       skip generating SimpleInit rootfs to speed up building."
	echo " 	--no-exception-disp:     do not display exception information in DEBUG builds."
	echo "	--acpi, -A:              compile the Munch DSDT using iasl."
	echo "	--clean, -C:             clean workspace and output."
	echo "	--distclean, -D:         clean up all files that are not in repo."
	echo "	--outputdir, -O:         output folder."
	echo "	--boot, -b:              fastboot boot image."
	echo "	--fixclang, -f:          fix build using Clang by suppressing -Os flag."
	echo "	--installer-zip, -z:     generate flashable installer zip."
	echo "	--help, -h:              show this help."
	echo
	echo "MainPage: https://github.com/0xSelenicDove/edk2-msm-munch"
	exit "${1}"
}

function _error(){ echo "${@}" >&2;exit 1; }

function _build(){
	source "${_EDK2}/edksetup.sh"
	[ -d "${WORKSPACE}" ]||mkdir "${WORKSPACE}"
	set -x
	make -C "${_EDK2}/BaseTools"||exit "$?"

	source configs/sm8250.conf
	source configs/devices/munch.conf
	typeset -l SOC_PLATFORM_L="$SOC_PLATFORM"
	source Silicon/platform.sh.inc

	if "${GEN_ACPI}"
	then
		local ACPI_DIR="${WORKSPACE}/Build/munch/ACPI"
		local MUNCH_TABLES="${ROOTDIR}/Platform/Xiaomi/sm8250/AcpiTables/munch"
		mkdir -p "${ACPI_DIR}"
		iasl -ve -I "${MUNCH_TABLES}" -p "${ACPI_DIR}/DSDT" "${MUNCH_TABLES}/Dsdt.asl" || _error "iasl failed"
		cp "${ACPI_DIR}/DSDT.aml" "${MUNCH_TABLES}/DSDT.aml"
	fi

	# based on the instructions from edk2-platform
	rm -f "${OUTDIR}/boot-${DEVICE}.img" "${OUTDIR}/uefi-${DEVICE}"*

	case "${MODE}" in
		RELEASE) _MODE=RELEASE;;
		*) _MODE=DEBUG;;
	esac

	echo "Building BootShim"
	pushd "${ROOTDIR}/tools/BootShim"
	rm -f BootShim.bin BootShim.elf BootShim.Dualboot.bin BootShim.Dualboot.elf
	make UEFI_BASE=${FD_BASE} UEFI_SIZE=${FD_SIZE}
	popd

	mkdir -p "${ROOTDIR}/Common/edk2/Conf"
	cp "${ROOTDIR}/tools/"{build_rule.txt,tools_def.txt} "${ROOTDIR}/Common/edk2/Conf/"
	build \
		-s \
		-n 0 \
		-a AARCH64 \
		-t "${TOOLCHAIN}" \
		-p "${ROOTDIR}/Platform/${VENDOR_NAME}/${SOC_PLATFORM_L}/${PLATFORM_NAME}.dsc" \
		-b "${_MODE}" \
		-D FIRMWARE_VER="${GITCOMMIT}" \
		-D USE_UART="${USE_UART}" \
		-D FIX_CLANG="${FIX_CLANG}" \
		-D NO_EXCEPTION_DISPLAY="${NO_EXCEPTION_DISPLAY}" \
		-D FD_BASE="${FD_BASE}" -D FD_SIZE="${FD_SIZE}" \
		-D ENABLE_LINUX_UTILS="${ENABLE_LINUX_UTILS}" \
		||return "$?"
	platform_build_kernel||return "$?"
	platform_build_bootimg||return "$?"
	echo "Build done: ${OUTDIR}/boot-${DEVICE}.img"

	if "${GEN_INSTALLER_ZIP}"
	then
		cp "${WORKSPACE}/Build/${DEVICE}/${_MODE}_${TOOLCHAIN}/FV/${SOC_PLATFORM}_UEFI.fd" "${ROOTDIR}/tools/Installer/${DEVICE}_UEFI.fd"
		cp "${ROOTDIR}/tools/BootShim/BootShim.Dualboot.bin" "${ROOTDIR}/tools/Installer/BootShim.Dualboot.bin"
		pushd "${ROOTDIR}/tools/Installer/"
		./pack.sh
		popd
		mv "${ROOTDIR}/tools/Installer/installer.zip" "${OUTDIR}/uefi-installer-${DEVICE}.zip"
		rm -f "${ROOTDIR}/tools/Installer/${DEVICE}_UEFI.fd"
		rm -f "${ROOTDIR}/tools/Installer/BootShim.Dualboot.bin"
		echo "Pack done: ${OUTDIR}/uefi-installer-${DEVICE}.zip"
	fi
	set +x
}

function _clean(){ rm --one-file-system --recursive --force "${WORKSPACE}"./workspace "${OUTDIR}"/boot-*.img "${OUTDIR}"/uefi-installer-*.zip "${OUTDIR}"/uefi-*.img*; }

function _distclean(){ if [ -d .git ];then git clean -xdf;else _clean;fi; }

OUTDIR="${PWD}"
ROOTDIR="$(realpath "$(dirname "$0")")"
cd "${ROOTDIR}"||exit 1
typeset -l DEVICE
typeset -u MODE
DEVICE=""
MODE=RELEASE
CHINESE=false
CLEAN=false
DISTCLEAN=false
TOOLCHAIN=CLANG38
export FIX_CLANG=0
USE_UART=0
NO_EXCEPTION_DISPLAY=0
export ROOTDIR OUTDIR
export GEN_ACPI=false
export GEN_ROOTFS=true
export GEN_INSTALLER_ZIP=false
export FASTBOOT=false
OPTS="$(getopt -o t:d:hfbczACDO:r:u -l toolchain:,device:,help,fixclang,boot,chinese,acpi,skip-rootfs-gen,no-exception-disp,installer-zip,uart,clean,distclean,outputdir:,release: -n 'build.sh' -- "$@")"||exit 1
eval set -- "${OPTS}"
while true
do	case "${1}" in
		-d|--device) DEVICE="${2}";shift 2;;
		-b|--boot) FASTBOOT=true;shift;;
		-c|--chinese) CHINESE=true;shift;;
		-A|--acpi) GEN_ACPI=true;shift;;
		-C|--clean) CLEAN=true;shift;;
		-D|--distclean) DISTCLEAN=true;shift;;
		-O|--outputdir) OUTDIR="${2}";shift 2;;
		--skip-rootfs-gen) GEN_ROOTFS=false;shift;;
		--no-exception-disp) NO_EXCEPTION_DISPLAY=1;shift;;
		-r|--release) MODE="${2}";shift 2;;
		-t|--toolchain) TOOLCHAIN="${2}";shift 2;;
		-u|--uart) USE_UART=1;shift;;
		-f|--fixclang) FIX_CLANG=1;shift;;
		-z|--installer-zip) GEN_INSTALLER_ZIP=true;ENABLE_LINUX_UTILS=1;shift;;
		-h|--help) _help 0;shift;;
		--) shift;break;;
		*) _help 1;;
	esac
done
if "${DISTCLEAN}";then _distclean;exit "$?";fi
if "${CLEAN}";then _clean;exit "$?";fi
[ -z "${DEVICE}" ]&&_help 1
[ "${DEVICE}" = munch ] || _error "Unsupported device: ${DEVICE}. Use --device munch."
if ! [ -f Common/edk2/edksetup.sh ] && ! [ -f ../edk2/edksetup.sh ]
then
	set -e
	echo "Updating submodules"
	if "${CHINESE}"
	then
		vim -u NONE -N .gitmodules -c "%s/github.com/hub.nuaa.cf/g" -c ":wq"
		git submodule init;git submodule update --depth 1
		pushd Common/edk2
		vim -u NONE -N .gitmodules -c "%s/github.com/hub.nuaa.cf/g" -c ":wq"
		git submodule init;git submodule update
		pushd CryptoPkg/Library/OpensslLib/openssl
		git submodule set-url boringssl https://hub.nuaa.cf/google/boringssl
		vim -u NONE -N .gitmodules -c "%s/github.com/hub.nuaa.cf/g" -c ":wq"
		git submodule init;git submodule update
		git checkout .gitmodules
		popd
		git checkout .gitmodules
		popd
		pushd Common/edk2-platforms
		vim -u NONE -N .gitmodules -c "%s/github.com/hub.nuaa.cf/g" -c ":wq"
		git submodule init;git submodule update
		git checkout .gitmodules
		popd
		pushd GPLDrivers/Library/SimpleInit
		git submodule set-url libs/freetype https://hub.nuaa.cf/freetype/freetype.git
		vim -u NONE -N .gitmodules -c "%s/github.com/hub.nuaa.cf/g" -c ":wq"
		git submodule init;git submodule update
		popd
		git checkout .gitmodules
		git submodule init;git submodule update --recursive
	else
		git submodule init;git submodule update --depth 1
		pushd Common/edk2
		git submodule init;git submodule update
		popd
		pushd Common/edk2-platforms
		git submodule init;git submodule update
		popd
		pushd GPLDrivers/Library/SimpleInit
		git submodule init;git submodule update
		popd
		pushd tools/Installer
		git submodule init;git submodule update
		popd
	fi
	set +e
fi
for i in "${EDK2}" ./Common/edk2 ../edk2
do
	if [ -n "${i}" ]&&[ -f "${i}/edksetup.sh" ]
	then
		_EDK2="$(realpath "${i}")"
		break
	fi
done
for i in "${EDK2_PLATFORMS}" ./Common/edk2-platforms ../edk2-platforms
do
	if [ -n "${i}" ]&&[ -d "${i}/Platform" ]
	then
		_EDK2_PLATFORMS="$(realpath "${i}")"
		break
	fi
done
for i in "${SIMPLE_INIT}" GPLDrivers/Library/SimpleInit ./simple-init ../simple-init
do
	if [ -n "${i}" ]&&[ -f "${i}/SimpleInit.inc" ]
	then
		_SIMPLE_INIT="$(realpath "${i}")"
		break
	fi
done
[ -n "${_EDK2}" ]||_error "EDK2 not found, please see README.md"
[ -n "${_EDK2_PLATFORMS}" ]||_error "EDK2 Platforms not found, please see README.md"
[ -n "${_SIMPLE_INIT}" ]||_error "SimpleInit not found, please see README.md"
echo "EDK2 Path: ${_EDK2}"
echo "EDK2_PLATFORMS Path: ${_EDK2_PLATFORMS}"
export CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
export GCC5_AARCH64_PREFIX="${CROSS_COMPILE}"
export CLANG38_AARCH64_PREFIX="${CROSS_COMPILE}"
export PACKAGES_PATH="$_EDK2:$_EDK2_PLATFORMS:$_SIMPLE_INIT:$PWD:$PWD/GPLDrivers"
export WORKSPACE="${OUTDIR}/workspace"
GITCOMMIT="$(git describe --tags --always)"||GITCOMMIT="unknown"
export GITCOMMIT
echo > ramdisk
set -e
mkdir -p "${_SIMPLE_INIT}/build" "${_SIMPLE_INIT}/root/usr/share/locale"
for i in "${_SIMPLE_INIT}/po/"*.po
do
	[ -f "${i}" ]||continue
	_name="$(basename "$i" .po)"
	_path="${_SIMPLE_INIT}/root/usr/share/locale/${_name}/LC_MESSAGES"
	mkdir -p "${_path}"
	msgfmt -o "${_path}/simple-init.mo" "${i}"
done

if "${GEN_ROOTFS}"
then
	 bash "${_SIMPLE_INIT}/scripts/gen-rootfs-source.sh" \
		"${_SIMPLE_INIT}" \
		"${_SIMPLE_INIT}/build"
fi

_build

if "${FASTBOOT}"
then
    fastboot boot "${OUTDIR}/boot-${DEVICE}.img"
fi
