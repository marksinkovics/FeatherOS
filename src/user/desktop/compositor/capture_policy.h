#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_CAPTURE_POLICY_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_CAPTURE_POLICY_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

// Who may Capture (docs/design/screenshot.md I1): a RoleCapture holder that the user launched,
// and the Tester in a test build.
bool CapturePermitted(uint32_t roles, bool by_user);

// Whether a notice may keep NoticeShowFolder and NoticeShowFile (I18): a RoleCapture holder, and
// the Tester in a test build.
bool ShowFolderPermitted(uint32_t roles);

// Whether CapturesPerSecond holds for a client with these roles.
bool CaptureRated(uint32_t roles);

} // namespace FeatherOS::Desktop

#endif
