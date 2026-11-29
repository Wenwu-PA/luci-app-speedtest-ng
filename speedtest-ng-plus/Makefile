# SPDX-License-Identifier: GPL-3.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=luci-app-speedtest-ng-plus
PKG_VERSION:=0.1.30
PKG_RELEASE:=1
PKG_LICENSE:=GPL-3.0-only
include $(INCLUDE_DIR)/package.mk

define Package/luci-app-speedtest-ng-plus
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=3. Applications
  TITLE:=Speedtest by Wenwu (DIRECT / VPN)
  DEPENDS:=+luci-base +libcurl +libjson-c +libstdcpp +flock +ca-bundle +ucode +ucode-mod-fs +iperf3 +socat
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/main.cpp ./src/iperf-runner.h ./src/vpn-adaptive.h $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CXX) $(TARGET_CPPFLAGS) $(TARGET_CXXFLAGS) -std=c++17 -Os -ffunction-sections -fdata-sections $(PKG_BUILD_DIR)/main.cpp $(TARGET_LDFLAGS) -Wl,--gc-sections -lcurl -ljson-c -o $(PKG_BUILD_DIR)/speedtest-ng-plus
endef

define Package/luci-app-speedtest-ng-plus/conffiles
/etc/config/speedtest-ng-plus
endef

define Package/luci-app-speedtest-ng-plus/install
	$(INSTALL_DIR) $(1)
	$(CP) ./root/* $(1)/
	chmod 600 $(1)/etc/config/speedtest-ng-plus
	$(INSTALL_DIR) $(1)/www
	$(CP) ./htdocs/* $(1)/www/
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/speedtest-ng-plus $(1)/usr/bin/speedtest-ng-plus
	$(INSTALL_BIN) ./root/usr/share/speedtest-ng-plus/helper $(1)/usr/share/speedtest-ng-plus/helper
endef
$(eval $(call BuildPackage,luci-app-speedtest-ng-plus))
