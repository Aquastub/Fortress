
const fs = require('fs');
const path = require('path');
const express = require('express');

function configureBodyParsers(app) {
	// Large native inventory saves exceeded the 100 KB Express default (HTTP 413).
	app.use("/fortnite/api/game/v2/ot65/zone/leave", express.json({limit:"8mb"}));
	app.use(express.json());
	app.use(express.urlencoded({ extended: true }));
}

module.exports = (app) => {
    // log every request
    app.use((req, res, next) => {
        console.log(`[${new Date().toLocaleString()}] ${req.method} ${req.url}`);

		res._json = res.json;
		res.json = function(obj) {
			// Keep whatever status res.status() set; writeHead(200) here used to
			// turn every 400/401/404/409/413/500 into a 200 and break the client.
			if (!res.headersSent) res.setHeader("Content-Type", "application/json");
			res.end(JSON.stringify(obj));
		};

        next();
    });

	configureBodyParsers(app);

	fs.readdirSync(path.join(__dirname, 'routes')).forEach((route) => {
		if (!route.endsWith('.js')) return;
		
		try {
			require(path.join(__dirname, 'routes', route))(app);
		} catch (error) {
			console.error(`Error loading route ${route}: ${error}`);
		}
	});

	app.all('*', (req, res) => {
		res.status(404).json({ error: 'Not Found' });
		console.log(`[${new Date().toLocaleString()}] \x1b[31m${req.method} ${req.url} Not Found\x1b[0m`);
	});
};
module.exports.configureBodyParsers = configureBodyParsers;
