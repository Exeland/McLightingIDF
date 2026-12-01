const json_tag_menu = "menu";
const json_tag_html = "html";
const json_tag_html_input = "inpt";
const json_tag_html_select = "sel";
const json_tag_html_timex = "timex";
const json_tag_html_btn = "btn"
const json_tag_html_menu = "menu";

const json_tag_id = "id";
const json_tag_id_pswd = "pswd";
const json_tag_id_ssid = "ssid";
const json_tag_id_enbl = "enbl";
const json_tag_id_hst = "hst";
const json_tag_id_prt = "prt";
const json_tag_id_usr = "usr";
const json_tag_id_clnt = "clnt";
const json_tag_id_tpc = "tpc";
const json_tag_id_val = "val";

const json_tag_type = "type";
const json_tag_type_password = "pswd";
const json_tag_type_text = "txt";
const json_tag_type_checkbox = "chbx";
const json_tag_type_number = "num";
const json_tag_type_date = "date";

const json_tag_type_date_time = "date_time";

const json_tag_value = "val";
const json_tag_options = "opt";

const sett_file_name = "settings.conf";

var menu_Json = {};
var sett_Json = {};

function draw_btns(id){
	let html = "";
	html += "<div class='row'><div class='col-6'>";
	html += html_btn_choose_file("load_from_file", "green", "upload_sett_file");
	html += "</div><div class='col-6'>";
	html += html_simple_btn("update_from_dev", "green", "load()");
	html += "</div></div>";
	html += "<div class='row'><div class='col-6'>";
	html += html_simple_btn("save_to_file", "green", "download_sett_file()");
	html += "</div><div class='col-6'>";
	html += html_simple_btn("save_to_dev", "red", "save()");
	html += "</div></div>";
	html += "<div class='row'><div class='col-6'>";
	html += "</div><div class='col-6'>";
	html += html_simple_btn("reset", "red", "reset()");
	html += "</div></div>";
	_(id).innerHTML = html;
}

async function load() {
	_("settingsList").innerHTML = "";
	_("sett_btns").innerHTML = "";
	sett_Json = {};
	menu_Json = await getJSONData("sett_menu.json");
	parse_sett_val_json(menu_Json, "menu", sett_Json);
	await load_vals(menu_Json, sett_Json);
	console.log("load menu");
	update_menu("menu", "settingsList");
	draw_btns("sett_btns");
}

function update_menu(json_name, html_id) {
	// console.log("json_name:", json_name, ", html_id: ", html_id);
	draw_menu(html_id, esc(json_name));
}

function toggle_menu(json_name, html_id) {
	let obj = _(html_id);
	if (obj.innerHTML == "") {
		update_menu(json_name, html_id);
	}
	else {
		obj.innerHTML = "";
	}
}

async function load_vals(menu_Json, sett_Json) {
	for (key in sett_Json) {
		const val_Json = await getJSONData("sett_" + key + ".json");
		// console.log("val_Json:", val_Json);
		for (key1 in val_Json) {
			// console.log("key1:", key1);
			for (let j = 0; j < sett_Json[key].length; j++) {
				if (key1 == sett_Json[key][j][json_tag_id]) {
					sett_Json[key][j][json_tag_value] = val_Json[key1];
				}
			}
			if (menu_Json.hasOwnProperty(key)) {
				for (let j = 0; j < menu_Json[key].length; j++) {
					if (key1 == menu_Json[key][j][json_tag_id]) {
						menu_Json[key][j][json_tag_value] = val_Json[key1];
					}
				}
			}
		}
	}
}

function parse_sett_val_json(menu_json, menu_name, ret_val_json) {
	// console.log("menu name:", menu_name);
	// console.log("json data:", menu_json);

	if (!isEmptyObject(menu_json)) {
		if (menu_json.hasOwnProperty(menu_name)) {
			const sort_json = menu_json[menu_name];
			let json2;
			// console.log("sort_json",sort_json);
			for (let i = 0; i < sort_json.length; i++) {
				const param_json = sort_json[i];
				// console.log("param_json:", param_json);
				if (param_json.hasOwnProperty(json_tag_html) &&
					param_json.hasOwnProperty(json_tag_id)) {
					// console.log("json_tag_html:", param_json[json_tag_html]);
					switch (param_json[json_tag_html]) {
						case json_tag_html_menu: {
							if (param_json.hasOwnProperty(json_tag_value)) {
								let arr = param_json[json_tag_value];
								let len = arr.length;
								console.log("arr:", arr, "len:", len);
								for (let j = 0; j < len; j++) {
									// console.log("arr", j, arr[j]);
									ret_val_json[arr[j]] = [];
									parse_sett_val_json(menu_json, arr[j], ret_val_json);
									// console.log("menu ret_val_json", ret_val_json);
								}
							}
							break;
						}

						case json_tag_html_select:
						case json_tag_html_timex:
						case json_tag_html_input: {
							let tmp = {};
							tmp[json_tag_id] = param_json[json_tag_id];
							if (param_json.hasOwnProperty(json_tag_value)) {
								tmp[json_tag_value] = param_json[json_tag_value];
							}
							ret_val_json[menu_name].push(tmp);
							break;
						};
					}
				}
			}
		}
	}
}

function set_html_start(json_type, json_id, html_sub_id) {
	return "<div class='row'>"
		+ "<div class='col-6'>"
		+ "<label class='settingName "
		+ ((json_type == json_tag_type_checkbox) ? "labelFix" : "")
		+ "' for='" + json_id + "'>" + lang("setting_name_" + html_sub_id) + ":</label>"
		+ "</div>"
		+ "<div class='col-6'>";
}

function set_html_end(html_sub_id) {
	return "</div>"
		+ "</div>"
		+ "<div class='row'>"
		+ "<div class='col-12'>"
		+ "<p>" + lang("setting_desc_" + html_sub_id) + "</p>"
		+ "</div>"
		+ "</div>";
}

function draw_menu(html_id, js_key) {
	if (menu_Json.hasOwnProperty(js_key)) {
		let m_json = menu_Json[js_key];
		let html = "";

		// console.log(m_json);

		for (let i = 0; i < m_json.length; i++) {
			const cur_sett_json = m_json[i];
			// console.log("param_json:", cur_sett_json);
			if (cur_sett_json.hasOwnProperty(json_tag_html) &&
				cur_sett_json.hasOwnProperty(json_tag_id)) {
				let json_html = cur_sett_json[json_tag_html];
				let json_id = cur_sett_json[json_tag_id];
				let json_type;
				let json_value;
				let json_option;
				let html_sub_id;


				if (cur_sett_json.hasOwnProperty(json_tag_value)) {
					json_value = cur_sett_json[json_tag_value];
				}

				if (sett_Json.hasOwnProperty(js_key)) {
					let l = sett_Json[js_key].length;
					for (let k = 0; k < l; k++) {
						if (sett_Json[js_key][k].hasOwnProperty(json_tag_id) &&
							sett_Json[js_key][k].hasOwnProperty(json_tag_value) &&
							(sett_Json[js_key][k][json_tag_id]) == json_id) {
							json_value = sett_Json[js_key][k][json_tag_value];
							break;
						}
					}
				}
				if (cur_sett_json.hasOwnProperty(json_tag_type)) {
					json_type = cur_sett_json[json_tag_type];
				}
				if (cur_sett_json.hasOwnProperty(json_tag_options)) {
					json_option = cur_sett_json[json_tag_options];
				}

				html_sub_id = js_key + "_" + json_id;

				// console.log("html_sub_id: " + html_sub_id);
				// console.log("html: " + json_html);
				// console.log("id: " + json_id);
				// console.log("type: " + json_type);
				// console.log("value: " + json_value);
				// console.log("option: " + json_option);

				switch (json_html) {

					case json_tag_html_menu: {
						html += "<hr>";
						for (let i = 0; i < json_value.length; i++) {
							const tmp_val = json_value[i];
							// console.log(tmp_val);
							html += "<label id=\"set_menu_" +
								tmp_val +
								"\" class=\"button\" style=\"width:100%;\" onclick='toggle_menu(\"" +
								tmp_val +
								"\",\"set_submenu_" + tmp_val +
								"\")'>" +
								lang("setting_name_" + tmp_val) + "</label>";
							html += "<div id=\"set_submenu_" + tmp_val + "\"></div>";
							html += "<hr>";
						}
						break;
					}

					case json_tag_html_input:
						switch (json_type) {

							case json_tag_type_checkbox: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<label class='checkBoxContainer'><input type='checkbox' name='" + html_sub_id + "' " + (json_value ? "checked" : "") + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.checked)'><span class='checkmark'></span></label>"
								+ set_html_end(html_sub_id);
								break;
							}

							case json_tag_type_number: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<input type='number' name='" + html_sub_id + "' value=" + json_value + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",parseInt(this.value))'>"
								+ set_html_end(html_sub_id);
								break;
							}

							case json_tag_type_text: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<input type='text' name='" + html_sub_id + "' value='" + json_value.toString() + "' " + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.value)'>"
								+ set_html_end(html_sub_id);
								break;
							}

							case json_tag_type_password: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<input type='password' id='s_" + html_sub_id + "' value='" + json_value.toString() + "' " + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.value)'>"
								+ "<div class='row'>"
								+ "<button id='s_btn_" + html_sub_id + "' onclick='show_pswd(\"s_" + html_sub_id + "\", this)' class=\"left\">" + lang("show") + "</button>"
								+ "</div>"
								+ set_html_end(html_sub_id);
								break;
							}

							default: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<input type='" + json_type + "' name='" + html_sub_id + "' value='" + json_value.toString() + "' " + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.value)'>"
								+ set_html_end(html_sub_id);
							}
						}

						break;

					case json_tag_html_select:
						html += set_html_start(json_type, json_id, html_sub_id)
						+ "<select "
						+ " id='s_" + html_sub_id + "'"
						+ " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.value)'>";
						for (let i = 0; i < json_option.length; i++) {
							html += "<option value=\"" + json_option[i] +"\"";
							if (json_option[i] == json_value)
								html += " selected";
							html += ">" + lang("setting_name_" + html_sub_id + "_" + json_option[i]) + "</option >";
						}
						html += " </select>"
						+ set_html_end(html_sub_id);
						break

					case json_tag_html_timex:
						switch (json_type) {

							case json_tag_type_date_time: {
								const tm = new Date(json_value * 1000);
								const f_time = new Intl.DateTimeFormat('ru', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
								const f_date = new Intl.DateTimeFormat('ru', { day: '2-digit', month: '2-digit', year: 'numeric' });
								const t = f_time.format(tm);
								const d = f_date.format(tm);

								const d_id = html_sub_id + '_d';
								const t_id = html_sub_id + '_t';

								html += set_html_start(json_type, json_id, d_id)
								+ "<input type='text' name='" + d_id + "' id='" + d_id + "' value='" + d + "' " + " onchange='set_time_val(\"" + t_id + "\",\"" + d_id + "\",\"" + js_key + "\",\"" + json_id + "\")'>"
								+ set_html_end(d_id)
								+ set_html_start(json_type, json_id, t_id)
								+ "<input type='text' name='" + t_id + "' id='" + t_id + "' value='" + t + "' " + " onchange='set_time_val(\"" + t_id + "\",\"" + d_id + "\",\"" + js_key + "\",\"" + json_id + "\")'>"
								+ set_html_end(t_id);

								_(html_id).innerHTML = html;
								let obj_tm = _(t_id);
								AddAutoSlash(obj_tm, [23,59,59], ":");
								break;
							}

							default: {
								html += set_html_start(json_type, json_id, html_sub_id)
								+ "<input type='text' name='" + html_sub_id + "' value='" + json_value.toString() + "' " + " onchange='set_val(\"" + js_key + "\",\"" + json_id + "\",this.value)'>"
								+ set_html_end(html_sub_id);
							}

						}
						break;

					case json_tag_html_btn: {
						html += set_html_start(json_type, json_id, html_sub_id)
						+ "<button " + json_value + ">" + lang(html_sub_id) + "</button>"
						+ set_html_end(html_sub_id);
						break;
					}

					default:
						break;
				}

			}
		}
		_(html_id).innerHTML = html;
	}
}

function setup_logic() {
	let lgc_type = document.getElementById("s_logic_type").value;
	console.log("logic type:", lgc_type);
	if (lgc_type > 0) {
		redirect("logic_"+lgc_type+".html");
	}
}
function set_time_val(t_id, d_id, key, id) {
	let d_parts = _(d_id).value.split('.');
	let t_parts = _(t_id).value.split(':');

	if (d_parts.length != 3){
		_(d_id).value = "";
		return;
	}
	if(t_parts.length != 3){
		_(t_id).value = "";
		return;
	}

	let t = new Date(d_parts[2], d_parts[1] - 1, d_parts[0], t_parts[0], t_parts[1], t_parts[2]);
	if (t && t > 0) {
		let t_val = t.getTime() / 1000
		// console.log("set date: ", _(d_id).value);
		// console.log("set time: ", _(t_id).value);
		// console.log("set x time:", t_val);
		set_val(key, id, t_val)
	}
}

function set_val(key, id, value) {
	console.log('set_val:', key, id, value)
	if (key && id && sett_Json.hasOwnProperty(key)) {
		let curr_json = sett_Json[key];
		let len = curr_json.length;
		for (let i = 0; i < len; i++) {
			console.log(curr_json[i][esc(json_tag_id)])
			if (curr_json[i][esc(json_tag_id)] === id) {
				sett_Json[key][i][esc(json_tag_value)] = value;
			}
		}
	}
}

function update_savesett_frome_json(e) {
	let file_json = JSON.parse(e.target.result);
	console.info(file_json);
	for (let key in file_json) {
		if (sett_Json.hasOwnProperty(key)) {
			let merge1 = file_json[key];
			let merge2 = sett_Json[key];
			let len = merge1.length;
			for (let i = 0; i < len; i++) {
				let id = merge1[i][esc(json_tag_id)];
				let value = merge1[i][esc(json_tag_value)];
				for (let j = 0; j < len; j++) {
					if (id === merge2[j][esc(json_tag_id)]) {
						console.log("update:", key, id, value);
						sett_Json[key][j][esc(json_tag_value)] = value;
						break;
					}
				}
			}
		}
	}
	update_menu("menu", "settingsList");
}

function upload_sett_file(id) {
	upload_file(id, update_savesett_frome_json);
}

function download_sett_file() {
	download_file(sett_file_name, sett_Json);
}

async function save() {
	let adr;
	let flg_change = false;
	for (let key in sett_Json) {
		if (sett_Json.hasOwnProperty(key) &&
			menu_Json.hasOwnProperty(key)) {
			let merge1 = sett_Json[key];
			let merge2 = menu_Json[key];
			let len = merge1.length;
			for (let i = 0; i < len; i++) {
				if (merge1[i][esc(json_tag_value)] != merge2[i][esc(json_tag_value)]) {
					let val = merge1[i][esc(json_tag_value)];
					adr = "run?cmd=set " + key + "." + merge1[i][esc(json_tag_id)] + ' ';
					if (typeof val === "string") { adr += '"'; }
					adr += val;
					if (typeof val === "string") { adr += '"'; }
					console.log(adr);
					const response = await fetch(adr);
					if (response.ok) {
						flg_change = true;
					}
				}
			}
		}
	}
	if (flg_change) {
		adr = "run?cmd=save settings";
		await fetch(adr);
		console.log(adr);
		setTimeout(function () {
			load();
		}, 1000);
	}
}

async function sync_time() {
	let response;
	const today = new Date();
	let adr = "run?cmd=set sys.t " + Math.round(today.getTime() / 1000);
	console.log(adr);
	response = await fetch(adr);
	if (response.ok) {
		adr = "run?cmd=set sys.tz " + today.getTimezoneOffset() / 60;
		console.log(adr);
		await fetch(adr);
		load();
	}
}

function reset() {
	adr = "run?cmd=reset";
	fetch(adr);
}