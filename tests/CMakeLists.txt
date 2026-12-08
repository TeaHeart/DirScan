# 内核行为的探针测试。依赖 Qt6::Test——只有顶层 BUILD_TESTING=ON 时才会被加进来，
# 所以给别人装库/出程序时不会连带要求这个组件。
#
# 它不是"跑完就绿"的回归测试：断言只覆盖跟机器无关的事实（几套 API 对同一棵树说法
# 一致、普通文件的大小对得上、拒访问的文件打得开与否），ACL 和链接类型相关的结论
# 一律只打印——那些数一旦被断言钉死，换台机器或升个 Qt 就是红的，而它们恰恰是最
# 需要人看一眼的部分。

find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

add_executable(tst_fileapis tst_fileapis.cpp)
target_link_libraries(tst_fileapis PRIVATE Qt6::Test Qt6::Core)

add_test(NAME tst_fileapis COMMAND tst_fileapis)

# 端到端：拿同一个测试树跑真实扫描，钉住"隐藏项要扫到""链接目录不跟进去"。
add_executable(tst_scanworker tst_scanworker.cpp)
target_link_libraries(tst_scanworker PRIVATE Qt6::Test DirScanCore)

add_test(NAME tst_scanworker COMMAND tst_scanworker)
