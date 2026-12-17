FROM node:22-alpine
WORKDIR /app
COPY package*.json ./
RUN npm ci --no-audit --no-fund 2>/dev/null || npm install --no-audit --no-fund
COPY . .
# Rewrites are compiled into the build, so the backend URL is a build arg.
ARG LAZYCODER_WEB_BACKEND=http://backend:8788
ENV LAZYCODER_WEB_BACKEND=$LAZYCODER_WEB_BACKEND
RUN npm run build
EXPOSE 3000
CMD ["npm", "run", "start"]
