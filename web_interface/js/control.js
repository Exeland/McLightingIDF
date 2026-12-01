var cmnd_ready = true;
var last_cmnd = null;

var dev_state = {
    color : [0, 0, 0],
    speed: 0,
    brghtns: 0,
    mode: 0
};

function mess_cb(res){
    if(last_cmnd != null){
        let cmnd = last_cmnd
        cmnd_ready = false;
        last_cmnd = null;
        getFile(cmnd, mess_cb);
    }
    else{
        cmnd_ready = true;
    }
}

function cmnd_send(mess){
    if(cmnd_ready){
        cmnd_ready = false;
        getFile(mess, mess_cb);
    }
    else{
        last_cmnd = mess;
    }
}

function setColR(r){dev_state.color[0] = r; set_dev_state("color", dev_state.color)}
function setColG(g){dev_state.color[1] = g; set_dev_state("color", dev_state.color)}
function setColB(b){dev_state.color[2] = b; set_dev_state("color", dev_state.color)}

function set_dev_state(name, value){
    if(name in dev_state){
        dev_state[name] = value;
        console.log("Set " + name + " :" + dev_state[name]);
        if (name == "color"){
            cmnd_send("run?cmd=setcolor " +  dev_state.color[0] + " " + dev_state.color[1] + " " + dev_state.color[2]);
        }
        else{
            cmnd_send("run?cmd=set" + name + " " + dev_state[name]);
        }
    }
}

function refreshValues(callback){
    getFile("state.json", function (res) {
        let json_parse = JSON.parse(res);
        dev_state["color"] = json_parse["color"];
        dev_state["speed"] = json_parse["speed"];
        dev_state["brghtns"] = json_parse["brghtns"];
        dev_state["mode"] = json_parse["mode"];
        if (callback != undefined){
            callback(res);
        }
	});
}