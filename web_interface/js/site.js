var langJson = {};

const Menu_List_tab = ["modes", "wheel","settings","about"]

function _(name) {
	return document.getElementById(name);
}

function esc(str) {
	if (str) {
		return str.toString()
			.replace(/&/g, '&amp;')
			.replace(/</g, '&lt;')
			.replace(/>/g, '&gt;')
			.replace(/\"/g, '&quot;')
			.replace(/\'/g, '&#39;')
			.replace(/\//g, '&#x2F;');
	}
	return "";
}

function isEmptyObject(obj) {
	for (var prop in obj) {
		if (Object.prototype.hasOwnProperty.call(obj, prop)) {
			return false;
		}
	}
	return true;
}

function convertLineBreaks(str) {
	if (str) {
		str = str.toString();
		str = str.replace(/(?:\r\n|\r|\n)/g, '<br>');
		return str;
	}
	return "";
}

function showMessage(msg) {
	if (msg.startsWith("ERROR")) {
		_("status").style.backgroundColor = "#d33";
		_("status").innerHTML = lang("disconnected");

		console.error("disconnected (" + msg + ")");
	} else if (msg.startsWith("LOADING")) {
		_("status").style.backgroundColor = "#fc0";
		_("status").innerHTML = lang("loading");
	} else {
		_("status").style.backgroundColor = "#3c5";
		_("status").innerHTML = lang("connected");

		console.log("" + msg + "");
	}
}

function download_file(name, txt){
    var element = document.createElement('a');
	var content = JSON.stringify(txt);
    element.setAttribute('href', 'data:text/plain;charset=utf-8,' + encodeURIComponent(content));
    element.setAttribute('download', name);
    element.style.display = 'none';
	element.method = 'post';
	element.target = '_blank'
    document.body.appendChild(element);
    element.click();
    document.body.removeChild(element);
}

function upload_file(id, cb_fun){
	let elmnt = _(id);
	var file = elmnt.files[0];
	if (file && file.name) {
		let reader = new FileReader(); // built in API
		
		console.log('Selected file: ', file.name)

		// Closure to capture the file information.
		reader.onload = ( e ) => {
			cb_fun(e);
			elmnt.value = "" // clear
		};
	
		// Read the file as text.
		reader.readAsText( file );
	}
	else{
		console.log('File is not selected')
	}
}

async function getJSONData(adr) {
	let json_data = {};
	try {
		const response = await fetch(adr);
		if (!response.ok) {
			throw new Error('Network response was not ok');
		}
		json_data = await response.json();
		console.log(json_data);
	} catch (error) {
		console.error(error);
	}
	return json_data;
}

function getFile(adr, callback, timeout, method, onTimeout, onError) {
	/* fallback stuff */
	if (adr === undefined) return;
	if (callback === undefined){
		console.log("callback undefined");
		callback = function (res) { };
	}
	if (timeout === undefined) timeout = 8000;
	if (method === undefined){
		console.log("method undefined");
		 method = "GET";
	}
	if (onTimeout === undefined) {
		console.log("onTimeout undefined");
		onTimeout = function () {
			showMessage("ERROR: timeout loading file " + adr);
		};
	}
	if (onError === undefined) {
		console.log("OnError undefined");
		onError = function () {
			showMessage("ERROR: loading file: " + adr);
		};
	}

	/* create request */
	var request = new XMLHttpRequest();

	/* set parameter for request */
	request.open(method, encodeURI(adr), true);
	request.timeout = timeout;
	request.ontimeout = onTimeout;
	request.onerror = onError;
	request.overrideMimeType("application/json");

	request.onreadystatechange = function () {
		if (this.readyState === XMLHttpRequest.DONE) {
			const status = this.status;
			if ((status >= 200) && (status < 300)) {
				setTimeout(showMessage, 100, "connected");
				callback(this.responseText);
			}
			else if ((status >= 300) && (status < 400)){
				redirect(this.getResponseHeader("Location"));
			}
			else {
				showMessage("ERROR: loading file: " + adr);
				onError(status);
			}
		}
	};

	/* send request */
	request.send();
	console.log(adr);
}

function lang(key) {
	return convertLineBreaks(esc(langJson[key] ? langJson[key] : key));
}

function parseLang(fileStr) {
	langJson = JSON.parse(fileStr);
	// if (langJson["lang"] != "en") {// no need to update the HTML	
		var elements = document.querySelectorAll("[data-translate]");
		for (i = 0; i < elements.length; i++) {
			let element = elements[i];
			let translation = lang(element.getAttribute("data-translate"))
			if (translation) {
				element.innerHTML = translation;
			}
		}
	// }
	document.querySelector('html').setAttribute("lang", langJson["lang"]);
	if (typeof (load) === 'function') load();
}

function drawmenu() {
	if (_("menuList")) {
		let html = "<nav><ul class=\"menu\">";

		for(let i in Menu_List_tab){
			html += "<li><a href=\"" + Menu_List_tab[i] + ".html\" data-translate=\"" + Menu_List_tab[i] + "\">" + Menu_List_tab[i] + "</a></li>";
		}
		html += "<li><a href=\"login.html\" data-translate=\"Logout\" onclick='logout()'>Logout</a></li>";
		html += "</nav>";
		html += "<div id=\"status\"></div>";
		
		_("menuList").innerHTML = html;
	}
}

function html_btn_choose_file(name, color, fun){
	let id = "open_file_inpt_" + name;
	return "<button onclick=\"document.getElementById('"
	       + id 
		   + "').click();\""
		   + "class=\"" + color
		   + "\"style=\"width:100%;\">"
		   + lang(name)
		   + "</button>"
		   + "<input onchange=\"" 
		   + fun 
		   + "('" 
		   + id
		   + "')\" accept='.conf' id=\""
		   + id
		   + "\"type=\"file\">";
}

function html_simple_btn(name, color, fun){
	return "<button id=\"id_smpl_btn_"
			+ name
			+ "\" onclick=\"" 
			+ fun
			+ "\" class=\""
			+ color
			+ "\" style=\"width:100%;\">"
			+ lang(name)
			+"</button>";
}


function loadLang() {
	// drawmenu();
	getFile("lang/default.lang",
		parseLang,
		2000,
		"GET",
		function () {
			getFile("lang/ru.lang", parseLang);
		}, function () {
			getFile("lang/en.lang", parseLang);
		}
	);
}
function redirect(url) {
	if(url){
		console.log("redirect", url);
		window.location.href = url;
	}
}

function check_Entr(e, f_do){
    if(e.keyCode === 13){
        f_do();
    } 
}

function show_pswd(id, btn) {
	let x = _(id);
	if (x.type === "password") {
		btn.innerHTML = lang("hide");
		x.type = "text";
	} else {
		btn.innerHTML = lang("show");
		x.type = "password";
	}
}


function checkValue(str, max) {
    if (str.charAt(0) !== '0') {
        var num = parseInt(str);
        if (isNaN(num) || num <= 0 || num > max) num = 0;
        str = num > parseInt(max.toString().charAt(0)) && num.toString().length == 1 ? '0' + num : num.toString();
    };
    return str;
};

function AutoSlash(obj_tm, flg_sign, slash, max) {
    let input = obj_tm.value;
    let sign = '';

    if (/\D\/$/.test(input)) input = input.substr(0, input.length - 3);
    // console.log("input:", input);
    if (flg_sign) {
        if ((input[0] == '-') || (input[0] == '+')) {
            sign = (input[0] == '-') ? '-' : '+';
        }
        else if (input[1]) {
            sign = '+';
        }
    }

    let values = input.split(slash).map(function (v, i) {
        // console.log(v);
        return v.replace(/\D/g, '').substr(0, max[i].toString().length);
    });

    for (let i = 0; i < max.length; i++) {
        if (values[i]) values[i] = checkValue(values[i], max[i]);
    }

    let output = values.map(function (v, i) {
        // console.log("v: ", v);
        // console.log("i :", i);
        // console.log("max length:", max[i].toString().length);
        return (v.length == max[i].toString().length) && (i < 2) ? (v + slash) : v;
    });
    // console.log(output);
    let str_sz = 0;
    for (let i = 0; i< max.length; i++) {       
        str_sz += max[i].toString().length;
    }
    obj_tm.value = sign + output.join('').substr(0, str_sz + (max.length-1));
}

function AddAutoSlash(obj_tm, max, slash, time_clear, fun_check_sign) {
    obj_tm.addEventListener("input", function (e) {
        AutoSlash(this, fun_check_sign ? fun_check_sign() : false, slash, max);
    });
    obj_tm.addEventListener("click", function (e) {
        this.value = '';
    });
    obj_tm.addEventListener("blur", function (e) {
        let max_len = 2*max.length + (max.length-1);
        if(fun_check_sign && fun_check_sign()){
            max_len += 1;
        }
        // const max_len = fun_check_sign ? (fun_check_sign() ? 6 : 5) : 5;
        if (this.value.length < max_len) {
            this.value = time_clear;
        }
    });
}

function textTimeToSeconds(textTime) {
	// const [hours, minutes, seconds] = textTime.split(':').map(Number);
	// return (hours * 3600) + (minutes * 60) + seconds;
	const t = textTime.split(':').map(Number);
	console.log(t);
	if(t.length == 2){
		return (t[0] * 60) + t[1];
	}
	else{
		return (t[0] * 3600) + (t[1] * 60) + t[2];
	}
}

function secondsToTextTime(seconds, flg_hours) {
	let hours;
	let minutes;
	let remainingSeconds;
	let formattedHours;
	if(flg_hours){
		hours = Math.floor(seconds / 3600);
		formattedHours = hours.toString().padStart(2, '0');
	}
	minutes = Math.floor((seconds % 3600) / 60);
	remainingSeconds = seconds % 60;

	const formattedMinutes = minutes.toString().padStart(2, '0');
	const formattedSeconds = remainingSeconds.toString().padStart(2, '0');

	if(flg_hours){
		return `${formattedHours}:${formattedMinutes}:${formattedSeconds}`;
	}
	else{
		return `${formattedMinutes}:${formattedSeconds}`;	
	}

}

function login() {
    console.log("login");
    getFile("run?cmd=pswd " + _("lgpsw").value, 
	    function () {
            setTimeout(redirect, 100, "index.html")
        } ,
		2000,
		"POST",
		function () {
			redirect("login.html");
		}, function () {
			redirect("login.html");
		});
}

function logout() {
    console.log("logout");
    getFile("run?cmd=logout", function (res) {
            setTimeout(redirect, 100, "login.html")
        },
		2000,
		"POST",
		function () {
			redirect("login.html");
		}, function () {
			redirect("login.html");
		});
}

window.addEventListener('load', function () {
	drawmenu();
	_("status").style.backgroundColor = "#3c5";
	_("status").innerHTML = "connected";
})