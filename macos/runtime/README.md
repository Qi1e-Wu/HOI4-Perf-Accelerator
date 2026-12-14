# HOI4 Mac Runtime 与单机实测

本地 Mod 仅调整地图图标分组。游戏原版的 `common/defines/00_graphics.lua` 将 `MAPICON_GROUP_PASSES` 设为 20，The Fire Rises 将它设为 10。Mod 在数值高于 6 时调低到 6。大量调动或缩放时图标可能更晚聚合。这不表示帧率或过日速度会提升 40%。C++ 空军算法仍只在离线程序中运行。

**兼容性**　实测目标为 macOS Steam 版 HOI4 1.20.2.0。Mod 会影响游戏校验和。使用独立的单机播放集，避开需要原校验和的联机或成就。正式 Mod 不调节模拟速度、AI、事件、战争、补给、抗锯齿或帧率上限。每次开局只写一条游戏日志，不给每个国家增加每日或每周回调。禁用后重启游戏即可恢复原定义。

## 先在独立目录试跑

需要 Python 3.9+、已经运行的 Steam、已关闭的 HOI4、默认游戏目录，以及只包含创意工坊 Mod 的当前播放集。启动器里启用过本地 Runtime 也可以，工具会在两组中分别明确选择是否载入。以下命令在本目录内执行。

```sh
python3 -B -m unittest discover -v
runs="$(mktemp -d)"
python3 -B trial.py "$runs/control" --days 60
python3 -B trial.py "$runs/icons" --days 60 --icons
python3 -B evidence.py --home "$runs/icons" --baseline "$runs/control/report.json" --require runtime
```

每次试跑使用一个全新的私有目录。使用游戏的 `-userdir`、`-start_tag=USA` 参数从美国新开局。保留原有创意工坊模组顺序和禁用的 DLC 列表，只复制描述文件、设置和海军距离缓存。测试配置为静音、1280×720 窗口，关闭自动存档和云端生涯写入。测试工具检查常用设置、主日志和存档的修改时间，只终止自己启动的测试进程。它不会更改 Steam 的启动参数、原始播放集或启动器数据库。原始日志可能含有本机信息，请只分享去除个人数据的汇总。

- 仅验证进地图和参数赋值时使用 `trial.py 新目录 --icons`，不加 `--days`。
- `--days` 在对照和实验两组都加入独立计时 Mod。实测启动参数请求五速时，TFR 可能仍按每游戏小时 1 秒等待。计时 Mod 将各档的等待时间统一置零，在美国每日回调中记录一次时间点。它只出现在测试副本里。该测量属于无等待新开局测试，不能等同于同档手动五速、同一随机种子或纯模拟 CPU 时间。
- 每轮从相同游戏时刻开始，连续记录 N+1 个标记，得到 N 个逐日间隔。按游戏每年 365 天计，使用本机单调时钟，以约 10 毫秒的间隔检查日志。记录的是标记写到日志被观察到的时间，包含系统调度、游戏渲染及事件开销。遇到日志合并、日期缺失、提前退出、超时或隔离检查失败，该轮不可计入。
- `--threads`、`--samples` 和 `--hz` 只供单独验证线程数、抗锯齿或刷新上限的实验使用。它们是请求值，不能由命令行本身推定引擎采纳。不要在对照图标优化时同时更改其他参数。

## 如何解读验证结果

- `selected` 表示当前 `dlc_load.json` 中选择了本地 Mod。对照基线需来自未选中该 Mod 的完整启动。
- `--require loaded` 检查版本、其他 Mod、顺序、DLC、日志时序、完整启动和实际加载。只有新启动通过时 `mod_loaded_in_new_run` 才为真。
- `--require map` 还要求本次单机开局日志中出现一次 `MAC_RUNTIME_V2 map_start`。它只证明检查脚本执行。读档不保证触发开局回调。
- `--require runtime` 还要求本地 Mod 在最后且有 Lua 读回 6 的记录。发行版可能只在退出时向标准输出发送这条信息。试跑工具等游戏正常退出后，仅将精确匹配的标记和该轮启动编号写入 `runtime-observation.json`。正常 Steam 启动若没有捕获标准输出，就会缺少这一项证据。若已有更低的值，Mod 保留该值并且不会声称它写入了 6。
- 任何必需证据缺失时返回退出码 1。省略 `--require` 时只输出报告。参数写入也不能排除后续覆盖，无法单独证明每帧处理量、帧率或过日收益。

## 可选的 Steam 安装

在未开启本地 Mod 时先跑完一局作为基线。关闭游戏和启动器，执行以下命令。

```sh
python3 -B evidence.py > before.json
python3 -B install.py install
```

安装工具只创建用户 Mod 目录内的 `mac_runtime.mod` 和 `mac_runtime/`。在 Paradox 启动器的独立播放集中启用 **HOI4 Mac Runtime**，放在所有现有 Mod 之后。The Fire Rises 会替换 `common/on_actions`，排在它之前的检查脚本可能被覆盖。从 Steam 启动并新开单机地图后，用 `python3 -B evidence.py --baseline before.json --require map` 核对执行。

卸载时先从播放集中停用或移除，退出启动器，再运行 `python3 -B install.py remove`。检测到其他文件、符号链接或个人修改时，卸载器会保留现场并报告冲突。

## 多轮对照

每组建议至少三轮，用相同的测试配置，按 A、B、B、A、A、B 先后运行。A 为仅计时，B 额外使用 `--icons`。为检查 CPU 配置，可以另一批次只给 B 增加 `--threads 10`，不加 `--icons`，并在汇总时使用 `--factor threads`。最早一轮应为对照。

```sh
python3 -B compare.py --control a1/report.json a2/report.json a3/report.json \
    --candidate b1/report.json b2/report.json b3/report.json
```

汇总只接收完整轮次，核验日期、设置、计时脚本、Mod 和启动编号。实验前保持游戏文件与创意工坊内容不变。工具不对创意工坊目录逐文件计算哈希。报告各轮总耗时、单日中位数、P95、最长日和两组总耗时中位数。正的 `time_saved_percent` 代表候选组较快。只有每组至少三轮、最慢候选也快于最快对照，且中位数改善超过对照极差，才标记 `clear_separation`。该标记用于筛选复测对象，不是统计显著性检验。随机开局不保证相同事件序列，不能代替同档状态对照。

## 同档重放

要剔除新开局初始条件差异，可以生成仅用于测试的本地月初自动存档，然后从副本重复加载。不会选择个人存档。计时 Mod 在生成和重放时都需要存在。只用于对照线程等保持播放集一致的参数。图标 Mod 在新开局验证，读档不会再次执行开局标记。

```sh
runs="$(mktemp -d)"
python3 -B trial.py "$runs/seed" --make-seed
python3 -B trial.py "$runs/default" --seed "$runs/seed" --days 60
python3 -B trial.py "$runs/ten" --seed "$runs/seed" --days 60 --threads 10
python3 -B compare.py --factor threads --control "$runs/default/report.json" \
    --candidate "$runs/ten/report.json"
```

`--make-seed` 只在隔离目录启用每月自动存档，跑 35 个游戏日，写入本地存档的 SHA-256 和日期。重放将自动存档关闭，校验播放集、计时文件、存档哈希、游戏版本和实际开局日期。游戏结束时再次检查副本内容。启动参数使用 `-continuelastsave`。工具只接受在隔离测试里生成的本地 `autosave.hoi4`，不接受云端存档或任意外部文件引用。包含游戏数据的测试目录留在本机，勿上传到仓库。

比较器拒绝混用不同起点，也会核对游戏报告的读档错误。比较可见事件时保留游戏日期、文本和顺序，忽略现实时间戳、设备恢复和计时标记。若事件不同或没有可见事件，不能给出明确的重放收益信号。即使所有可见事件一致，也无法据此校验未记录的 AI 决策、随机数状态或全部游戏世界。

### 过日的 CPU 与内存

在两组同档重放中都加上 `--counters`，使用原生 ARM64 Python。每次观察到游戏日报时读取该测试进程的系统计数，首尾差分排除启动和读档。发生读取失败、进程变更、计数回退或仅有一组启用计数时会拒绝比较。

- `total_s` 为现实中等了多少秒，`cpu_s` 为所有线程累计使用的 CPU 秒数，包括用户态和系统态。例如 60 秒里消耗 240 个 CPU 秒，平均相当于 4 个忙碌核心。游戏渲染线程也计入。
- `time_saved_percent` 和 `cpu_time_saved_percent` 分开报告。降低 CPU 用量同时延长过日时间的候选不应作为提速方案。
- `max_sampled_footprint_mib` 是每日采样中最大的游戏进程物理内存负担，包含引擎自身。它可能漏掉短暂峰值，不能单凭两轮差值证明优化的额外内存一定小于 2 GiB。缓存本身仍需单独限制。

### TFR 的 AI 策略预筛选

只在临时测试播放集里启用。游戏随附的 `common/ai_strategy/_documentation.md` 把 `allowed` 定义为策略第一层筛选。下例中只有 AAA 才可能满足 `enable`。生成器把这个必要条件交给引擎提前过滤，同时保留完整的原始条件。日期、战争状态和其他可变值依旧实时计算。

```text
allowed = { tag = AAA }
enable = { tag = AAA date > 2030.1.1 }
```

当前仅支持以 The Fire Rises 开头的本地创意工坊播放集。依次读取模组，后加载的同路径文件覆盖早先文件。只接受启用条件首项为固定三字母国家代码、代码在国家表中、策略名唯一且有明确终止条件的策略。不提取 `original_tag`、变量、作用域、否定分支或组合条件中的代码，不替换原有 `allowed`。不识别的语法或目录结构会中止实验。国家筛选由游戏本身管理，不跨局缓存战争状态。动态国家和内战仍需实测。

两组都在隔离目录的计时 Mod 中写入相同路径的文件。对照组写入未经修改的字节，实验组添加筛选。原始创意工坊和个人播放集保持不变。每次从当前文件重新生成，限制单个输入 1 MiB、总计 4 MiB。生成文件只供本地测试，别上传或长期启用，模组更新后重新生成。

```sh
# 使用上文 --make-seed 生成的独立档
python3 -B trial.py "$runs/a" --seed "$runs/seed" --days 60 --counters --ai-filter control
python3 -B trial.py "$runs/b" --seed "$runs/seed" --days 60 --counters --ai-filter indexed
python3 -B compare.py --factor ai --control "$runs/a/report.json" --candidate "$runs/b/report.json"
```

试跑结束后重新核对创意工坊输入和生成文件。比较器检查策略加载清单、顺序、引擎报告的数量与错误信息，不允许缺失文件或追加错误。加载清单只记录逻辑路径，单凭它不能确定每条规则被调用。

要单独验证引擎执行，用同一测试存档和 `--days 12 --counters` 分别试跑 `--ai-filter probe-a` 和 `--ai-filter probe-b`。诊断组从本机 TFR 选择两条相同国家、未来日期的策略，在国家条件前后各加一条计数日志，交叉交换哪条策略启用筛选。报告中的 `ai_filter.probe` 分别显示进入次数及通过国家条件的次数。每个时间点的通过次数必须相同。诊断会产生额外日志，比较器拒绝将它计入常规耗时。两条策略的结果不能外推为全部策略或整局提速比例。

### 20 国大兵团检查点

测试工具只在新建的隔离档内构造额外负载。日常开发运行 `python3 -B -m unittest discover` 和 CTest，常规测试不启动游戏。只在场景生成器定型、成组的计算改动准备好、发布回归这三个检查点执行端到端验证。保留已验过的存档供下一检查点使用。

```sh
python3 -B trial.py "$runs/heavy" --make-seed --pressure 750 --counters
python3 -B trial.py "$runs/full" --seed "$runs/heavy" --days 60 --timeout 400 --counters
```

- `--pressure` 只和 `--make-seed` 配合，支持 500、750 或 1,000 艘。以当前 TFR 2020 开局为目标。生成器从本机编制文件提取模板引用，生成 20 国各 125 个师、其中 5 国各 200 条空军联队记录，并给这 5 国均分额外舰艇。游戏原有单位继续存在，所以这些数值均为**额外负载**。它与离线 A 至 E 的固定总数不同。
- 仅在建档目录增加一次性的游戏事件和编制文件。它在 1 月底加载单位并增加测试冲突，改变这份测试档的世界状态。严禁将试验目录当成日常 Mod 使用。重放只复制月初存档和继续游戏所需的引用文件，不带入建档时的效果脚本。个人播放集、游戏安装目录和创意工坊文件均不写入。
- `pressure.war_before` 和 `war_after` 记录游戏中加压前后的参战国。生成前按本地州文件核对机场归属和等级，游戏中再逐国检查加载前后的师、舰艇、飞机增量。飞机总数不能推出联队数。另用独立的文本存档扫描统计师、舰艇和联队条目。只对建档副本启用文本存档。
- `pressure.save.world` 是月初全世界总数，`at_war` 是存档中存在交战关系的国家拥有的总数，包含未出动单位。`same_20_at_save` 只有在加压后和存档时均为指定的 20 国才为真。外交事件和盟友加入会让这个数变化，报告必须列出实际人数。重放时会核对同一存档、生成日志和当前统计是否一致。不要把含有模组或游戏数据的测试档提交到 Git。
