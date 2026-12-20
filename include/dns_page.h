#pragma once  // 同一编译单元只展开本头文件一次
static const char DNS_PAGE[] PROGMEM = "<!doctype html>\n"  // 把管理页常量存入固件，声明 HTML5 文档
    "<html lang=\"zh-CN\"><meta charset=\"utf-8\">\n"  // 指定简体中文与 UTF-8 编码
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"  // 按设备屏幕宽度设置移动端视口
    "<title>DNS 过滤</title>\n"  // 设置浏览器标签页标题
    "<style>\n"  // 开始内嵌样式，无需外部网络
    "*{box-sizing:border-box}body{max-width:780px;margin:auto;padding:24px 16px 60px;background:#f1f5f6;color:#162f37;font:15px/1.6 system-ui}\n"  // 统一尺寸计算，限制内容宽度并设置底色与字体
    "h1,h2,p{margin:0 0 12px}h2{font-size:18px}p,small{color:#51696f}\n"  // 设置标题层级和辅助说明的颜色
    "section,details{padding:20px;margin:14px 0;background:white;border:1px solid #dce5e6;border-radius:14px}\n"  // 为设置卡片和折叠面板添加边框与留白
    "label{display:block;margin:8px 0}input,textarea,button,a{font:inherit;border-radius:8px;padding:9px 12px}\n"  // 让标签独占一行，统一控件字号和内边距
    "input,textarea{border:1px solid #b6cbce;max-width:100%;accent-color:#09695d}\n"  // 限制输入框宽度并设置选中颜色
    "textarea{display:block;width:100%;resize:vertical;font:14px/1.5 monospace;margin:6px 0 12px}\n"  // 域名表使用等宽字体，只允许纵向调整
    "button,a{cursor:pointer;border:0;background:#09695d;color:white;text-decoration:none;display:inline-block}\n"  // 统一主按钮和下载链接外观
    ".row{display:flex;align-items:center;gap:8px;flex-wrap:wrap;margin:8px 0;overflow-wrap:anywhere}\n"  // 横向排列控件，窄屏允许换行
    ".row>*:first-child{flex:1}.secondary,a{background:#e6f1ef;color:#075c53}\n"  // 首项填充剩余宽度，次要操作采用浅色样式
    "summary{cursor:pointer;font-weight:600}#notice{position:sticky;top:6px;background:#193e46;color:white;border-radius:8px;padding:10px 15px}\n"  // 让折叠标题可点击，提示条滚动时吸附顶部
    "#notice:empty{display:none}#recent{overflow-wrap:anywhere;max-height:300px;overflow:auto}\n"  // 无提示时隐藏通知，较长的记录列表单独滚动
    "#device{background:linear-gradient(115deg,#10383f,#0a4746);color:#f5fffe;border:0;padding:22px 24px;font-variant-numeric:tabular-nums}\n"  // 深色面板与下方白色配置卡片区分
    "#device header{display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap}\n"  // 标题与更新时间在窄屏上可换行
    "#device h2{margin:0;display:flex;gap:9px;align-items:center}#device svg{width:23px;color:#74e3bf}\n"  // 标题旁显示设备运行指示图标
    "#device small,#device dt{font-size:13px;color:#b7d7d5}#device.stale small{color:#ffd777}\n"  // 刷新异常时突出提示
    "#device dl{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:16px 12px;margin:18px 0 0}\n"  // 六项指标分两排展示
    "#device dd{margin:3px 0 0;font-size:21px;line-height:1.4;font-weight:600}#device dd span{font-size:14px;font-weight:400}\n"  // 突出数值并缩小单位
    "#device .temp{font-size:28px}#device .temp span{font-size:18px}\n"  // 强调当前温度和平均温度
    "#device .divider{grid-column:1/-1;border-top:1px solid #ffffff2b}\n"  // 分隔温度与系统资源
    "#thermal{display:inline-flex;align-items:center;gap:7px;border-radius:8px;padding:5px 10px;font-size:15px;background:#ffffff12;color:#c5d7dc}\n"  // 使用文字和色点同时提示状态
    "#thermal:before{content:'';background:currentColor;width:8px;height:8px;border-radius:50%}\n"  // 状态圆点继承文字颜色
    "#thermal[data-level=\"0\"]{color:#7ef1ba}#thermal[data-level=\"1\"]{color:#ffdc70}\n"  // 正常为绿色，预警为黄色
    "#thermal[data-level=\"2\"]{color:#ffab64}#thermal[data-level=\"3\"]{color:#ff9292}\n"  // 节流为橙色，过热保护为红色
    "#device .cores{display:grid;grid-template-columns:1fr 1fr;gap:20px;margin-top:16px;padding-top:14px;border-top:1px solid #ffffff2b}\n"  // 在系统参数下方并排展示双核负载
    ".cores .reading{display:flex;align-items:center;justify-content:space-between;color:#b7d7d5;font-size:13px;gap:4px;flex-wrap:wrap}\n"  // 窄屏空间不足时允许读数换行
    ".cores b{color:#f5fffe;font-size:17px}.cores i{display:block;height:6px;border-radius:6px;background:#ffffff26;margin-top:7px;overflow:hidden}\n"  // 突出百分比并绘制进度条底色
    ".cores i span{display:block;height:100%;width:0;background:#74e3bf;border-radius:inherit;transition:width .3s}\n"  // 按使用率平滑调整填充宽度
    "#device #uptime{font-size:18px;line-height:1.7}\n"  // 为较长的运行时间预留显示宽度
    "@media(max-width:600px){#device{padding:17px}#device dl{grid-template-columns:1fr 1fr;gap:12px}#device .divider{display:none}#device header{display:block}#device small{display:block;margin-top:4px}#device dd,#device #uptime{font-size:17px}#device .temp{font-size:24px}}\n"  // 手机采用两列布局，避免数值挤压
    "</style>\n"  // 结束样式定义
    "<h1>DNS 过滤</h1>\n"  // 显示页面主标题
    "<div id=\"notice\" role=\"status\"></div>\n"  // 用于展示成功提示和错误信息
    "<form id=\"login\" hidden><input type=\"password\" name=\"pin\" placeholder=\"管理 PIN\" required><button>登录</button></form>\n"  // 初始隐藏登录表单，鉴权失败时再显示
    "<main hidden id=\"panel\">\n"  // 取得管理权限前隐藏配置内容
    "<section id=\"device\" aria-labelledby=\"deviceTitle\">\n"  // 登录后在所有配置项上方展示运行状态
    "<header><h2 id=\"deviceTitle\"><svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"M1 12h5l4-9 4 18 4-9h5\"/></svg>设备运行状态</h2><small id=\"updated\">正在读取…</small></header>\n"  // 右侧展示上次更新时间及刷新周期
    "<dl>\n"  // 用描述列表关联指标名称和数值
    "<div><dt>芯片温度</dt><dd class=\"temp\"><b id=\"temp\">—</b> <span>°C</span></dd></div>\n"  // 显示最近一次芯片温度采样
    "<div><dt>平均温度</dt><dd class=\"temp\"><b id=\"avg\">—</b> <span>°C</span></dd></div>\n"  // 显示温控使用的指数移动平均值
    "<div><dt>温控状态</dt><dd><span id=\"thermal\">等待读数</span></dd></div>\n"  // 从设备状态机读取实际温控级别
    "<div class=\"divider\" aria-hidden=\"true\"></div>\n"  // 宽屏下在两行数据之间绘制分隔线
    "<div><dt>CPU 主频</dt><dd><b id=\"cpu\">—</b> <span>MHz</span></dd></div>\n"  // 展示设备当前的 CPU 频率
    "<div><dt>剩余堆内存</dt><dd><b id=\"heap\">—</b> <span>KiB</span></dd></div>\n"  // 显示可用堆内存，单位为 1024 字节
    "<div><dt>运行时间</dt><dd id=\"uptime\">—</dd></div>\n"  // 显示设备启动以来经过的时间
    "</dl><div class=\"cores\" role=\"group\" aria-label=\"CPU 使用率，约 5 秒平均值\">\n"  // 说明双核的统计窗口
    "<div><div class=\"reading\">Core 0 使用率<b id=\"load0\">—</b></div><i aria-hidden=\"true\"><span id=\"bar0\"></span></i></div>\n"  // 核心 0 的百分比和进度条
    "<div><div class=\"reading\">Core 1 使用率<b id=\"load1\">—</b></div><i aria-hidden=\"true\"><span id=\"bar1\"></span></i></div>\n"  // 核心 1 的百分比和进度条
    "</div>\n"  // 结束双核负载区域
    "</section>\n"  // 结束设备状态面板
    "<section>\n"  // 开始 DNS 状态和规则区域
    "<div class=\"row\"><strong id=\"state\"></strong><button class=\"secondary\" id=\"refresh\">刷新状态</button></div>\n"  // 显示服务状态并提供手动刷新入口
    "<p id=\"link\"></p>\n"  // 为上游网络名、地址和信号预留位置
    "<p id=\"stats\"></p>\n"  // 展示缓存与上游查询统计
    "<form id=\"rules\">\n"  // 开始域名规则提交表单
    "<label><input type=\"checkbox\" id=\"dnsEnable\"> 启用域名列表过滤</label>\n"  // 控制允许和拒绝列表是否参与匹配
    "<p>始终阻止外部 DNS（TCP / UDP 53）。本机对 AAAA 查询返回空结果，关闭域名列表过滤也不影响这两项设置。</p>\n"  // 说明始终生效的外部 DNS 和 AAAA 策略
    "<label><input type=\"checkbox\" id=\"ipBlockerEnabled\"> 同时拦截已识别的目标 IP</label>\n"  // 选配目标 IP 层拦截
    "<p>每行一个域名。允许列表为空时，仅拦截拒绝列表中的域名。填写允许列表后，未匹配的域名也会被拦截。更具体的规则优先。</p>\n"  // 说明列表默认行为和匹配优先级
    "<label>允许列表<textarea id=\"dnsAllow\" rows=\"6\" spellcheck=\"false\"></textarea></label>\n"  // 允许域名按行编辑，禁用拼写检查
    "<label>拒绝列表<textarea id=\"dnsBlock\" rows=\"4\" spellcheck=\"false\"></textarea></label>\n"  // 拒绝域名使用独立文本区
    "<button>保存过滤规则</button>\n"  // 提交过滤设置
    "</form>\n"  // 结束规则表单
    "</section>\n"  // 结束 DNS 卡片
    "<section>\n"  // 开始上游网络管理区域
    "<h2>上游 Wi-Fi</h2>\n"  // 显示上游设置标题
    "<label><input type=\"checkbox\" id=\"upstreamEnable\"> 启用上游联网</label>\n"  // 切换是否连接上游路由器
    "<div id=\"networks\"></div>\n"  // 动态插入已保存的网络行
    "<form class=\"row\" id=\"add\"><input name=\"ssid\" placeholder=\"网络名称\" maxlength=\"32\" required><input name=\"pass\" type=\"password\" placeholder=\"密码（开放网络留空）\" maxlength=\"63\"><button>保存网络</button></form>\n"  // 收集上游 SSID 和可选密码
    "</section>\n"  // 结束上游管理卡片
    "<section>\n"  // 开始拦截统计区域
    "<h2 id=\"count\">拦截记录</h2>\n"  // 显示累计拦截次数
    "<div id=\"recent\"></div>\n"  // 容纳域名和各自命中次数
    "<div class=\"row\"><span></span><a id=\"csv\">导出 CSV</a><button class=\"secondary\" id=\"clear\">清空记录</button></div>\n"  // 提供 CSV 下载和清空记录操作
    "</section>\n"  // 结束统计区域
    "<details><summary>本机热点与访问 PIN</summary>\n"  // 默认折叠本机热点与安全设置
    "<p>保存热点设置会重启设备。密码留空会保留原密码。</p>\n"  // 提示网络中断与留空密码的行为
    "<form id=\"ap\" class=\"row\"><input name=\"ssid\" required maxlength=\"32\" placeholder=\"本机热点名称\"><input type=\"password\" name=\"pass\" minlength=\"8\" maxlength=\"63\" placeholder=\"新密码\"><button>保存并重启</button></form>\n"  // 提交热点名称和可选的新密码
    "<p>PIN 为 4 至 16 个字符，留空保存将取消 PIN。</p>\n"  // 说明 PIN 长度和取消方法
    "<form class=\"row\" id=\"security\"><input type=\"password\" name=\"pin\" minlength=\"4\" maxlength=\"16\" placeholder=\"新 PIN\"><button>保存 PIN</button></form>\n"  // 通过密码输入框修改或清除 PIN
    "</details>\n"  // 结束折叠设置区域
    "</main>\n"  // 结束需要授权的管理内容
    "<script>\n"  // 开始浏览器端交互逻辑
    "const $=id=>document.getElementById(id), base='/api/wifi-bridge/';\n"  // 定义按 ID 查找元素的简写和接口前缀
    "let token='';\n"  // 令牌仅保存在当前页面内存中
    "function message(s){$('notice').textContent=s}\n"  // 以纯文本显示提示，避免解释成 HTML
    "function run(fn){message('');return fn().catch(e=>message(e.message))}\n"  // 执行前清除旧提示，统一显示异步错误
    "async function api(path,data,signal){\n"  // 封装与设备通信的 HTTP 请求
    "  const options={cache:'no-store',signal};\n"  // 禁用缓存以获取实时状态
    "  if(data){options.method='POST';options.body=new URLSearchParams(data)}\n"  // 有表单数据时使用 POST 并编码字段
    "  const r=await fetch(path+'?token='+token,options);\n"  // 将会话令牌随请求发送
    "  if(r.status===403){\n"  // 处理设备拒绝访问的响应
    "    $('panel').hidden=true;$('login').hidden=false;\n"  // 隐藏配置并显示 PIN 输入表单
    "    throw Error(path==='/api/auth'?'PIN 错误':'请输入管理 PIN');\n"  // 区分登录错误和需要重新验证
    "  }\n"  // 结束未授权响应处理
    "  if(!r.ok)throw Error(r.status===413?'每个列表最多 3071 字节':await r.text());\n"  // 为超长规则提供明确提示，其余读取服务器错误
    "  return r;\n"  // 返回成功响应交给调用者解析
    "}\n"  // 结束请求封装
    "function row(parent,text){\n"  // 创建一行文本并返回容器
    "  const div=document.createElement('div'),span=document.createElement('span');\n"  // 分别创建行容器和文本节点
    "  div.className='row';span.textContent=text;div.append(span);parent.append(div);return div;\n"  // 通过 textContent 安全展示外部名称并插入页面
    "}\n"  // 结束行元素创建
    "function renderDevice(d){\n"  // 只更新状态面板，不改动操作中的表单
    "  const temp=v=>Number.isFinite(v)?v.toFixed(1):'—';\n"  // 无有效读数时显示占位符，避免误报零度
    "  $('temp').textContent=temp(d.chipTempC);$('avg').textContent=temp(d.chipTempAvgC);\n"  // 温度统一保留一位小数
    "  const ok=Number.isFinite(d.chipTempAvgC);\n"  // 温度未就绪时不显示正常状态
    "  $('thermal').textContent=ok?d.thermalStatus:'等待读数';\n"  // 显示设备返回的温控文字
    "  $('thermal').dataset.level=ok?d.thermalLevel:'';\n"  // 根据实际级别而非瞬时温度着色
    "  ;[d.cpu0Pct,d.cpu1Pct].forEach((pct,i)=>{\n"  // 使用同一次采样的两个核心读数
    "    const value=Number.isFinite(pct)?pct.toFixed(1)+'%':null;\n"  // 采样未完成时保留空值
    "    $('load'+i).textContent=value||'—';\n"  // 展示一位小数的百分比
    "    $('bar'+i).style.width=value||'0%';\n"  // 使进度条与文字同步
    "  });\n"  // 完成双核数据刷新
    "  $('cpu').textContent=d.cpuMHz;$('heap').textContent=(d.freeHeap/1024).toFixed(1);\n"  // 将堆内存从字节换算为 KiB
    "  const t=d.uptimeSec,days=Math.floor(t/86400),pad=n=>String(Math.floor(n)).padStart(2,'0');\n"  // 将累计秒数拆分为天和时分秒
    "  $('uptime').textContent=(days?days+'天 ':'')+[t/3600%24,t/60%60,t%60].map(pad).join(':');\n"  // 超过一天时保留天数
    "  $('device').classList.remove('stale');\n"  // 成功读取后恢复正常提示
    "  $('updated').textContent=new Date().toTimeString().slice(0,8)+' 更新 · 每 5 秒刷新';\n"  // 显示浏览器本地收到数据的时间
    "}\n"  // 结束设备状态渲染
    "let polling=false;\n"  // 防止同一页面堆积多次轮询
    "async function pollDevice(){\n"  // 按固定周期读取精简状态
    "  if(polling||document.hidden||$('panel').hidden)return;\n"  // 未登录、后台标签页和已有请求时跳过
    "  polling=true;\n"  // 标记请求正在处理
    "  const ctl=new AbortController(),timer=setTimeout(()=>ctl.abort(),4500);\n"  // 失联时在下一轮之前结束本次请求
    "  try{renderDevice(await (await api(base+'device',null,ctl.signal)).json())}\n"  // 仅读取轻量设备接口
    "  catch(e){\n"  // 处理网络异常或令牌失效
    "    if($('login').hidden){$('device').classList.add('stale');$('updated').textContent='数据未更新 · 正在重试'}\n"  // 保留最后一次成功的数据，注明已过时
    "    else message(e.message);\n"  // 需要重新登录时显示提示
    "  }finally{clearTimeout(timer);polling=false}\n"  // 释放超时定时器并允许下一轮请求
    "}\n"  // 结束轮询函数
    "setInterval(pollDevice,5000);\n"  // 前台每五秒请求一次状态
    "document.addEventListener('visibilitychange',pollDevice);\n"  // 返回页面时立即获取新读数
    "async function refresh(init=false){\n"  // 刷新状态，初始化时才覆盖规则编辑区
    "  const d=await (await api(base+'status')).json();\n"  // 获取状态并解码 JSON
    "  renderDevice(d);\n"  // 初始化和手动刷新时同时更新设备数据
    "  $('panel').hidden=false;$('login').hidden=true;\n"  // 验证成功后展示面板并收起登录框
    "  $('state').textContent=!d.dnsReady?'DNS 启动失败':d.dnsEnable?'DNS 过滤已启用':'DNS 过滤已关闭';\n"  // 区分启动失败、启用和关闭三种状态
    "  $('link').textContent=d.upstreamConnected?d.upstreamSSID+' · '+d.upstreamIP+' · '+d.upstreamRSSI+' dBm':'上游网络未连接';\n"  // 已连接时显示 SSID、IP 和信号强度
    "  $('stats').textContent='缓存命中 '+d.dnsHits+' 次 · 上游查询 '+d.dnsForwarded+' 次 · 超时 '+d.dnsTimeouts+' 次 · 繁忙 '+d.dnsBusy+' 次';\n"  // 展示累计命中、转发、超时和繁忙次数
    "  if(init){\n"  // 防止普通刷新覆盖尚未保存的编辑内容
    "    for(const k of ['dnsEnable','ipBlockerEnabled'])$(k).checked=d[k];\n"  // 还原域名过滤和 IP 拦截复选框
    "    for(const k of ['dnsAllow','dnsBlock'])$(k).value=d[k].trim().replace(/[\\s,;]+/g,'\\n');\n"  // 将不同分隔符统一为每行一项
    "  }\n"  // 结束初始化专用回填
    "  $('upstreamEnable').checked=d.upstreamEnable;\n"  // 同步上游联网开关
    "  $('networks').replaceChildren();\n"  // 移除上次渲染的网络行
    "  for(const n of d.upstreamNetworks){\n"  // 遍历已保存的上游网络
    "    const b=document.createElement('button');b.className='secondary';b.textContent='移除';\n"  // 为当前网络创建移除按钮
    "    b.onclick=()=>run(async()=>{await api(base+'delete',{ssid:n.ssid});await refresh()});\n"  // 按 SSID 请求删除，成功后刷新列表
    "    row($('networks'),n.ssid+(n.connected?' · 已连接':'')).append(b);\n"  // 显示名称和连接标记并附上按钮
    "  }\n"  // 结束网络行渲染
    "  $('count').textContent='拦截记录 · '+d.dnsBlockedTotal+' 次';\n"  // 在标题旁更新拦截总数
    "  $('recent').replaceChildren();\n"  // 清空旧域名统计节点
    "  for(const x of d.dnsBlockedRecent)row($('recent'),x.domain+' · '+x.count+' 次');\n"  // 逐项展示被拦截域名及次数
    "  $('csv').href=base+'blocked-download?token='+token;\n"  // 用当前会话生成 CSV 下载地址
    "}\n"  // 结束状态刷新
    "function form(id,fn){$(id).onsubmit=e=>{e.preventDefault();run(()=>fn(new FormData($(id))))}}\n"  // 阻止浏览器默认跳转，统一读取表单数据
    "form('login',async data=>{token=await (await api('/api/auth',data)).text();$('login').reset();await refresh(true)});\n"  // 验证 PIN 后保存令牌、清空输入并加载配置
    "form('rules',async()=>{\n"  // 注册规则保存回调
    "  const data={};\n"  // 准备提交字段
    "  for(const k of ['dnsEnable','ipBlockerEnabled'])data[k]=Number($(k).checked);\n"  // 将复选框布尔值换成零或一
    "  for(const k of ['dnsAllow','dnsBlock'])data[k]=$(k).value.trim().replace(/[\\s,;]+/g,' ');\n"  // 将多行域名整理为空格分隔的规则
    "  await api(base+'set',data);await refresh(true);message('过滤规则已保存');\n"  // 提交设置并用设备实际返回值刷新页面
    "});\n"  // 结束规则表单处理
    "form('add',async data=>{await api(base+'add',data);$('add').reset();await refresh();message('网络已保存，请确认已启用上游联网')});\n"  // 添加网络并清空表单，提醒检查联网开关
    "form('ap',async data=>{await api('/api/wifi',data);message('设备正在重启，请重新连接热点')});\n"  // 保存设备热点并提示重连
    "form('security',async data=>{await api('/api/pin',data);location.reload()});\n"  // 更改 PIN 后重新加载页面以验证新会话
    "$('upstreamEnable').onchange=()=>run(async()=>{\n"  // 监听上游开关变化
    "  try{await api(base+'set',{upstreamEnable:Number($('upstreamEnable').checked)})}\n"  // 向设备提交新的连接状态
    "  finally{await refresh()}\n"  // 无论请求是否成功都重新读取实际状态
    "});\n"  // 结束上游开关回调
    "$('clear').onclick=()=>run(async()=>{await api(base+'blocked-clear',{});await refresh()});\n"  // 提交清空请求后重新加载统计
    "$('refresh').onclick=()=>run(()=>refresh());\n"  // 绑定手动刷新并保留未保存的规则
    "run(()=>refresh(true));\n"  // 页面加载时主动请求初始配置
    "</script></html>";  // 结束脚本和 HTML，终止 C++ 页面常量
