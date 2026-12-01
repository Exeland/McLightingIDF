
var modes = [];

const sliders_name= [
    "red",
    "green",
    "blue",
    "speed",
    "brightness"
]

function draw_modes() {
    let html = "<div class=\"row\">";
    for (let i in modes) {
        let name =  modes[i];
        let col = ""
        // console.log("mode " + i + ":", name);
        if (i == dev_state["mode"]){
            col = "green"
        }
        html += "<div class=\"row\"><div class=\"col-12\">";
        html += html_simple_btn(name, col, "btn_click_mode(" + i + ")");
        html += "</div></div>";
    }
    html += "</div>";
    _("modes").innerHTML = html;   
}

function draw_sliders() {
    let html = "<div class=\"centered row\">";
    
    for (let i in sliders_name) {
        html += "<div>";
        html += "<label for=\"rng_" + sliders_name[i] + "\">"+ lang(sliders_name[i]) + "</label><br />";
        html += "<p class=\"range-field\"><input type=\"range\" id=\"rng_" + sliders_name[i] + "\" oninput=\"set_slider_"+ sliders_name[i] + "(this.value)\" min=\"0\" max=\"255\" /></p>";
        html += "</div>"
    }
    
    html += "</div>";
    _("sliders").innerHTML = html;
}

function set_slider_red(val){setColR(val);}
function set_slider_green(val){setColG(val);}
function set_slider_blue(val){setColB(val);}
function set_slider_speed(val){set_dev_state("speed", val);}
function set_slider_brightness(val){set_dev_state("brghtns", val)}

function btn_click_mode(mode){
    set_dev_state("mode", mode)
    draw_modes()
}

function send_off(){
    console.log("send off");
}

function send_tv(){
    console.log("send tv");
}

function load() {
	getFile("modes.json", function (res) {
        modes = JSON.parse(res)["names"];
        refreshValues(function(){
            console.log(modes);
            showMessage("connected");
            draw_sliders();
            _("rng_red").value = dev_state.color[0];
            _("rng_green").value = dev_state.color[1];
            _("rng_blue").value = dev_state.color[2];
            _("rng_speed").value = dev_state.speed;
            _("rng_brightness").value = dev_state.brghtns;
            draw_modes();
        });
	});


}