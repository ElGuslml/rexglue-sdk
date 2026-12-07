/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "xam/app/xam_apps.h"

#include <cstring>
#include <optional>

#include <rex/logging/log_category.h>
#include <rex/memory/endian.h>
#include "xam/categories.h"
#include <rex/platform/thread.h>
#include <rex/xam/title_lifecycle.h>
#include "xam/online/session_service.h"
#include "xam/stub_log.h"
#include "xam/xam_state.h"

namespace rex {
namespace xam {

using namespace rex::kernel;
namespace apps {
using namespace rex::kernel;

XLiveBaseApp::XLiveBaseApp(const XAMKernelInterfaces& title) : rex::xam::XAMApplet(title, 0xFC) {}

kernel::X_HRESULT XLiveBaseApp::DispatchMessageSync(u32 message, u32 buffer_ptr,
                                                    u32 buffer_length) {
  auto buffer = membase_.TranslateVirtual(buffer_ptr);
  switch (message) {
    case 0x00058004: {
      REX_ASSERT(!buffer_length || buffer_length == 4);
      REXXAM_DEBUG("XLiveBaseGetLogonId({:08X})", buffer_ptr);
      memory::store<be_u32>(buffer + 0, 1);
      return kernel::X_E_SUCCESS;
    }
    case 0x00058006: {
      REX_ASSERT(!buffer_length || buffer_length == 4);
      REXXAM_DEBUG("XLiveBaseGetNatType({:08X})", buffer_ptr);
      // XONLINE_NAT_OPEN
      memory::store<be_u32>(buffer + 0, 1);
      return kernel::X_E_SUCCESS;
    }
    case 0x00058007: {
      // The buffer holds dwServiceId and a pServiceInfo pointer to XONLINE_SERVICE_INFO.
      REXXAM_DEBUG("CXLiveLogon::GetServiceInfo({:08X}, {:08X})", buffer_ptr, buffer_length);
      // XONLINE_E_LOGON_NO_NETWORK_CONNECTION
      return 0x80151802;
    }
    case 0x00058020: {
      REX_XAM_STUB("CXLiveFriends::Enumerate({:08X}, {:08X})", buffer_ptr, buffer_length);
      return kernel::X_E_FAIL;
    }
    case 0x00058023: {
      // XInviteGetAcceptedInfo through XMsgInProcessCall: the second argument is the call's
      // argument list (16 bytes each, the value big endian at +8): a pointer to the user index,
      // then the XINVITE_INFO to fill (Guitar Hero: Metallica's sub_8254E648). Online play: the
      // invite last accepted.
      auto* sessions = CurrentXAM().GetOnlineSessions();
      const auto invite = sessions ? sessions->GetAcceptedInvite() : std::nullopt;
      if (!invite || !buffer_length) {
        REX_XAM_STUB("CXLiveMessaging::XMessageGameInviteGetAcceptedInfo({:08X}, {:08X})",
                     buffer_ptr, buffer_length);
        return kernel::X_E_FAIL;
      }
      const u8* args = membase_.TranslateVirtual<const u8*>(buffer_length);
      const u32 user_arg = static_cast<u32>(memory::load_and_swap<u64>(args + 8));
      const u32 user_index =
          user_arg < 4 ? user_arg : memory::load_and_swap<u32>(membase_.TranslateVirtual(user_arg));
      const u32 info_ptr = static_cast<u32>(memory::load_and_swap<u64>(args + 24));
      if (!info_ptr || user_index != invite->user_index) {
        REXXAM_WARN("XInviteGetAcceptedInfo: user {} (the invite is user {}'s), info {:08X}",
                    user_index, invite->user_index, info_ptr);
        return kernel::X_E_FAIL;
      }
      // XINVITE_INFO: the invitee, the inviter, the title, the host's XSESSION_INFO, from a
      // title invite.
      u8* info = membase_.TranslateVirtual<u8*>(info_ptr);
      std::memset(info, 0, 84);
      memory::store_and_swap<u64>(info + 0, invite->invitee);
      memory::store_and_swap<u64>(info + 8, invite->inviter);
      memory::store_and_swap<u32>(info + 16, CurrentXAM().GetTitleID());
      std::memcpy(info + 20, invite->info.xnkid.data(), online::kXnKidSize);
      std::memcpy(info + 28, &invite->info.host, sizeof(online::XNADDR));
      std::memcpy(info + 64, invite->info.xnkey.data(), online::kXnKeySize);
      memory::store_and_swap<u32>(info + 80, 1);
      REXXAM_INFO("XInviteGetAcceptedInfo({}): the invite from {:016X}", user_index,
                  invite->inviter);
      return kernel::X_E_SUCCESS;
    }
    case 0x0005800E: {
      // XUserMuteListQuery: {user index, XUID at +8, the answer at +16}; nobody is muted. A title
      // asks it for every remote talker each frame (Guitar Hero: Metallica's sub_8254FF00).
      if (buffer_ptr) {
        memory::store_and_swap<u32>(membase_.TranslateVirtual<u8*>(buffer_ptr) + 16, 0);
      }
      return kernel::X_E_SUCCESS;
    }
    case 0x00058046: {
      REX_XAM_STUB("XLiveBaseUnk58046({:08X}, {:08X})", buffer_ptr, buffer_length);
      return kernel::X_E_SUCCESS;
    }
    case 0x00058037: {
      REXXAM_DEBUG("XPresenceInitialize({:08X}, {:08X})", buffer_ptr, buffer_length);
      return kernel::X_E_SUCCESS;
    }
    default:
      break;
  }
  REXXAM_FAIL(kernel::X_E_FAIL,
              "Unimplemented XLIVEBASE message app={:08X}, msg={:08X}, arg1={:08X}, "
              "arg2={:08X}",
              GetAppID(), message, buffer_ptr, buffer_length);
}

}  // namespace apps

}  // namespace xam
}  // namespace rex
