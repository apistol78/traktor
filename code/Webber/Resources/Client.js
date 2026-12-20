/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

// Application location is kept in the URL fragment; start view has none.
function current_location()
{
	try
	{
		return decodeURIComponent(location.hash.substring(1));
	}
	catch (e)
	{
		return "";
	}
}

function location_url(loc)
{
	return loc == "" ? location.pathname + location.search : "#" + encodeURI(loc);
}

// Events are sent one at a time, so responses are applied in the order they were handled by the server.
var event_queue = [];

function send_event(body, navigating)
{
	event_queue.push({ body: body, navigating: navigating });
	if (event_queue.length == 1)
		send_next_event();
}

function send_next_event()
{
	var body = event_queue[0].body;
	var navigating = event_queue[0].navigating;

	var revision = document.querySelector("meta[name='webber-revision']");
	body += "&rev=" + revision.content;

	// Send values of all inputs with every event.
	var inputs = document.querySelectorAll("input[id], textarea[id]");
	for (var i = 0; i < inputs.length; ++i)
		body += "&" + inputs[i].id + "=" + encodeURIComponent(inputs[i].value);

	var xhttp = new XMLHttpRequest();

	xhttp.onreadystatechange = function()
	{
		if (xhttp.readyState != 4)
			return;

		// Stylesheets can tell that the page is no longer updated.
		document.body.classList.toggle("wtk_offline", xhttp.status == 0);

		// Session has expired; reload to start a new one.
		if (xhttp.status == 404)
			location.reload();

		if (xhttp.status == 200)
		{
			var j = JSON.parse(xhttp.responseText);
			for (var i in j)
			{
				var elm = document.getElementById(i);
				if (elm != null)
				{
					elm.innerHTML = j[i];

					// Edited text areas no longer follow their content.
					if (elm.tagName == "TEXTAREA")
						elm.value = elm.defaultValue;
				}
				else if (/^_[0-9]+$/.test(i))
				{
					// Page belongs to another session.
					location.reload();
				}
			}

			revision.content = j["_revision"];

			// New locations become history entries; navigation only corrects the current one.
			var loc = j["_location"];
			if (loc != null && loc != current_location())
			{
				if (navigating)
					history.replaceState(null, "", location_url(loc));
				else
					history.pushState(null, "", location_url(loc));
			}
		}
	}

	xhttp.onloadend = function()
	{
		event_queue.shift();
		arm_tickers();
		if (event_queue.length > 0)
			send_next_event();
	}

	xhttp.open("POST", "event", true);
	xhttp.setRequestHeader("Content-Type", "application/x-www-form-urlencoded");
	xhttp.setRequestHeader("X-Webber", "1");
	xhttp.send(body);
}

function post_event(widgetId, action)
{
	send_event("wid=" + widgetId + "&wa=" + action, false);
}

function fire_ticker(elm)
{
	elm.armed = false;
	if (elm.isConnected)
		send_event("wid=" + elm.id.substring(1) + "&wa=1", true);
}

// Tickers are armed again when their event has been handled, a slow server is never flooded.
function arm_tickers()
{
	document.querySelectorAll(".wtk_ticker").forEach(function(elm)
	{
		if (!elm.armed)
		{
			elm.armed = true;
			setTimeout(fire_ticker, elm.dataset.interval, elm);
		}
	});
}

// Base64 and percent encoding must keep the event within the server's 16 MB limit.
var c_maxFileSize = 10 * 1024 * 1024;

function post_file(input, widgetId)
{
	var file = input.files[0];
	input.value = "";
	if (file == null)
		return;

	if (file.size > c_maxFileSize)
	{
		alert("The file is too large; at most 10 MB can be uploaded.");
		return;
	}

	// File is sent as the upload widget's value; name and Base64 content separated by a line feed.
	var reader = new FileReader();
	reader.onload = function()
	{
		var data = reader.result.substring(reader.result.indexOf(",") + 1);
		send_event("wid=" + widgetId + "&wa=1&_" + widgetId + "=" + encodeURIComponent(file.name + "\n" + data), false);
	};
	reader.readAsDataURL(file);
}

function post_navigate(loc)
{
	send_event("nav=" + encodeURIComponent(loc), true);
}

window.addEventListener("popstate", function()
{
	post_navigate(current_location());
});

window.addEventListener("DOMContentLoaded", function()
{
	var meta = document.querySelector("meta[name='webber-location']");
	if (meta != null && meta.content != current_location())
		post_navigate(current_location());

	document.querySelectorAll(".wtk_ticker").forEach(fire_ticker);
});
