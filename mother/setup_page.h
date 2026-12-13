// Look of the mother's WiFi setup page (the "LPG-Setup-XXXX" hotspot).
// WiFiManager builds the page; this only restyles it and adds an intro.
// The phone on the hotspot has no internet, so everything must be in here:
// no online fonts, images or frameworks. Keep it small, the mother is near
// her memory limit.
#pragma once

// Added to the <head> of every setup page, after WiFiManager's own style,
// so these rules win. The gas tank logo is an SVG drawn inside the CSS
// (%23 is "#" in a data URL). Main colours: --r red, --rl light red.
const char SETUP_PAGE_STYLE[] = R"rawliteral(<style>
:root{--r:#c62828;--rl:#fdecea}
body{margin:0;background:#f6f1f1;color:#333;font-family:-apple-system,'Segoe UI',Roboto,Arial,sans-serif}
button,input{font-family:inherit}
body::before{content:'LPG Monitoring System';display:block;padding:86px 16px 46px;color:#fff;font-size:1.35rem;font-weight:700;letter-spacing:.3px;
background:url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 56'><g fill='%23fff'><rect x='13' width='14' height='5' rx='1.5'/><rect x='17' y='5' width='6' height='4'/><path d='M10 9h20a8 8 0 0 1 8 8v31H2V17a8 8 0 0 1 8-8z'/><path d='M6 50h28v6H6z'/></g><path d='M2 22h36M2 42h36' stroke='%23c62828' stroke-width='2'/><text x='20' y='36' text-anchor='middle' font-family='Arial' font-weight='700' font-size='9' fill='%23c62828'>LPG</text></svg>") no-repeat 50% 18px/40px 56px,linear-gradient(135deg,#d32f2f,#8e1b1b)}
body::after{content:'Mother unit \00B7  WiFi setup';display:block;padding:4px 0 24px;color:#aaa;font-size:.75rem}
.wrap{display:block;box-sizing:border-box;width:calc(100% - 24px);min-width:0;max-width:420px;margin:-30px auto 14px;padding:22px 20px;background:#fff;border-radius:14px;box-shadow:0 6px 24px rgba(0,0,0,.1)}
.wrap:has(#s)::before{content:'Choose your WiFi network';display:block;margin-bottom:6px;font-size:1.1rem;font-weight:700}
h1{display:none}
h3{display:inline-block;margin:0 0 12px;padding:5px 12px;border-radius:20px;background:var(--rl);color:var(--r);font-size:.85rem}
h3::before{content:'Device: ';font-weight:400}
.intro{margin:0;color:#555;line-height:1.5}
.steps{list-style:none;counter-reset:s;margin:14px 0 18px;padding:0}
.steps li{counter-increment:s;position:relative;margin:8px 0;padding:4px 0 4px 38px}
.steps li::before{content:counter(s);position:absolute;left:0;top:1px;width:26px;height:26px;line-height:26px;border-radius:50%;background:var(--r);color:#fff;text-align:center;font-size:.85rem;font-weight:700}
.note{margin:0 0 16px;color:#888;font-size:.8rem}
.wrap>div:not(.msg){display:flex;align-items:center;margin:8px 0;padding:0 8px 0 0;border:1px solid #eee;border-radius:10px}
.wrap>div:not(.msg):hover{border-color:var(--r);background:var(--rl)}
.wrap>div>a{flex:1;padding:13px 14px;color:#333;font-weight:600}
a:hover{color:var(--r);text-decoration:none}
.q{float:none}
label{display:block;margin:16px 0 6px;color:#555;font-size:.85rem;font-weight:600}
label[for=s]{font-size:0}
label[for=s]::after{content:'WiFi name';font-size:.85rem}
label[for=showpass]{display:inline;margin:0;font-weight:400;vertical-align:middle}
input{margin:0;padding:12px 14px;border:1px solid #ddd;border-radius:10px;background:#fafafa;font-size:1rem}
input:focus{outline:0;border-color:var(--r);background:#fff;box-shadow:0 0 0 3px rgba(198,40,40,.15)}
#p{margin-bottom:12px}
input[type=checkbox]{width:auto;margin:0 8px 0 2px;vertical-align:middle;accent-color:var(--r)}
button{background:var(--r);border-radius:10px;font-size:1.05rem;font-weight:600;line-height:2.8rem;box-shadow:0 3px 10px rgba(198,40,40,.3)}
button[name=refresh]{background:#fff;color:var(--r);border:2px solid var(--r);box-shadow:none;line-height:2.5rem}
hr{border:0;border-top:1px solid #eee;margin:18px 0}
.msg{margin:18px 0 4px;padding:14px 16px;border:0;border-left:4px solid #999;border-radius:10px;background:#f6f6f6;color:#444;line-height:1.5}
.msg.D{border-left-color:var(--r);background:var(--rl)}
.msg.S{border-left-color:#2e7d32;background:#eef7ee}
.wrap>.msg:first-child{margin-top:0}
</style>)rawliteral";

// Shown on the first page, above the "Configure WiFi" button.
const char SETUP_PAGE_INTRO[] = R"rawliteral(<p class='intro'>Connect this monitor to your home WiFi so its readings reach the web app.</p>
<ol class='steps'><li>Tap <b>Configure WiFi</b></li><li>Choose your home network</li><li>Enter its password, then tap <b>Save</b></li></ol>
<p class='note'>Only 2.4 GHz WiFi works. 5 GHz networks won't appear.</p>
)rawliteral";
