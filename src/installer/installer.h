/**
 * @file    installer/installer.h
 * @brief   InstallConfig and BootLanguages are always available. The
 *          extractor, its wizard and the desktop shortcut exist only in a
 *          REBLUE_BUILD_INSTALLER build.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "installer/boot_languages.h"
#include "installer/install_config.h"
#include "installer/language_job.h"
#include "installer/self_install.h"

#ifdef REBLUE_BUILD_INSTALLER
#include "installer/desktop_shortcut.h"
#include "installer/disc_install.h"
#include "installer/headless_setup.h"
#include "installer/installer_wizard.h"
#endif
