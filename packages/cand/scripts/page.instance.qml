              // CAND_PAYLOAD_260128 CAND_PAGE_260128
              // Full-screen overlay, model A (tile + page).
              CanPage {
                  id: canPage
                  x: 0
                  y: ConstantModel.MENU_BAR_Y
                  width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                  height: DEVICE_HEIGHT - ConstantModel.MENU_BAR_Y
                  z: 2000
                  onGoHome: close()
              }
