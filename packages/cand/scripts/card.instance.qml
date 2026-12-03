              // CAND_PAYLOAD_260128 CAND_CARD_260128 SCOURGE_APPS_CAROUSEL_260128
              // The tile hub is part of the native horizontal AppHomeScreen
              // carousel: overflow adds another real carousel page (no nested
              // pager, arrows or vertical scroll).
              ScourgeAppsRegistry { id: scourgeAppsRegistry }
              property var scourgeApps: scourgeAppsRegistry.apps
              property int scourgeTileColumns: Math.max(1, Math.floor(
                  (AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH) / 306))
              property int scourgePageCapacity: scourgeTileColumns * 2
              property int scourgeHubPageCount: Math.max(1, Math.min(8,
                  Math.ceil(scourgeApps.length / scourgePageCapacity)))
              property var scourgeAppComponents: [scourgeAppPage0, scourgeAppPage1, scourgeAppPage2, scourgeAppPage3, scourgeAppPage4, scourgeAppPage5, scourgeAppPage6, scourgeAppPage7]
              function appendScourgePages(pages) {
                  var n = Math.min(scourgeHubPageCount, scourgeAppComponents.length)
                  for (var i = 0; i < n; i++) pages.push(scourgeAppComponents[i])
                  return pages
              }

              Component {
                  id: scourgeAppPage0
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 0
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage1
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 1
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage2
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 2
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage3
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 3
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage4
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 4
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage5
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 5
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage6
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 6
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }

              Component {
                  id: scourgeAppPage7
                  Item {
                      width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
                      height: DEVICE_HEIGHT
                      ScourgeAppsPage {
                          anchors.fill: parent
                          apps: root.scourgeApps
                          pageIndex: 7
                          onGoBack: {
                              if (homepage.currentIndex > 0)
                                  homepage.currentIndex = homepage.currentIndex - 1
                          }
                      }
                  }
              }
